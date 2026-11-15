#include "xrfg/d3d12_history.hpp"
#include "xrfg/d3d12_frame_synthesizer.hpp"
#include "xrfg/dlss_motion_vectors.hpp"
#include "xrfg/d3d11_bridge.hpp"
#include "xrfg/d3d11_d3d12_interop.hpp"
#include "xrfg/frame_gpu_timer.hpp"
#include "xrfg/gpu_stats_sampler.hpp"
#include "xrfg/vulkan_d3d12_interop.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/generation_backpressure.hpp"
#include "xrfg/implicit_layer.hpp"
#include "xrfg/smooth_cursor_templates.hpp"
#include "xrfg/latency_control.hpp"
#include "xrfg/embedded_control.hpp"
#include "xrfg/provider_api.hpp"
#include <atomic>
#include "xrfg/openxr_fps_overlay.hpp"
#include "xrfg/steamvr_delivery.hpp"

#include <windows.h>
#include <psapi.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

namespace xrfg {
void set_optiscaler_embedded_delegation(bool active) noexcept;
}

namespace {

[[nodiscard]] std::filesystem::path current_layer_directory() noexcept;

namespace optiscaler_bootstrap {

using ProviderIdentity = int (*)(OFXR_OptiScalerProviderIdentityV2*);
using SetEmbeddedLayerActive = int (*)(int);
using NegotiateLayer = XrResult(XRAPI_PTR *)(
    const XrNegotiateLoaderInfo*,
    const char*,
    XrNegotiateApiLayerRequest*);

struct Exports {
    HMODULE module{};
    SetEmbeddedLayerActive set_active{};
    NegotiateLayer negotiate{};
};

[[nodiscard]] bool enumerate_modules(
    HMODULE* modules, DWORD capacity, DWORD* bytes) noexcept {
    __try {
        return EnumProcessModules(
                   GetCurrentProcess(), modules, capacity, bytes) != FALSE;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

[[nodiscard]] FARPROC find_export(HMODULE module, const char* name) noexcept {
    __try {
        return GetProcAddress(module, name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

[[nodiscard]] bool retain_export_module(
    FARPROC address, HMODULE expected, HMODULE* retained) noexcept {
    __try {
        HMODULE module = nullptr;
        if (address == nullptr ||
            !GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(address), &module)) {
            return false;
        }
        if (module != expected) {
            FreeLibrary(module);
            return false;
        }
        *retained = module;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

[[nodiscard]] bool query_identity(
    ProviderIdentity provider,
    OFXR_OptiScalerProviderIdentityV2* identity) {
    __try {
        return provider(identity) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

[[nodiscard]] bool set_active(
    SetEmbeddedLayerActive function, int active, int* result) {
    __try {
        *result = function(active);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

[[nodiscard]] bool delegate_negotiation(
    NegotiateLayer function,
    const XrNegotiateLoaderInfo* loader_info,
    const char* layer_name,
    XrNegotiateApiLayerRequest* layer_request,
    XrResult* result) {
    __try {
        *result = function(loader_info, layer_name, layer_request);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

[[nodiscard]] std::optional<Exports> find_optiscaler() noexcept {
    std::array<HMODULE, 1024> modules{};
    DWORD bytes = 0;
    if (!enumerate_modules(
            modules.data(), static_cast<DWORD>(sizeof(modules)), &bytes)) {
        return std::nullopt;
    }
    const std::size_t count =
        std::min<std::size_t>(bytes / sizeof(HMODULE), modules.size());
    for (std::size_t index = 0; index < count; ++index) {
        const HMODULE candidate = modules[index];
        if (candidate == nullptr) continue;

        const auto provider = reinterpret_cast<ProviderIdentity>(
            find_export(candidate, "OFXR_OptiScalerProviderV2"));
        HMODULE retained = nullptr;
        if (provider == nullptr ||
            !retain_export_module(
                reinterpret_cast<FARPROC>(provider), candidate, &retained)) {
            continue;
        }

        const auto activation = reinterpret_cast<SetEmbeddedLayerActive>(
            find_export(retained, "OFXR_SetEmbeddedLayerActiveV1"));
        const auto negotiation = reinterpret_cast<NegotiateLayer>(
            find_export(retained, "xrNegotiateLoaderApiLayerInterface"));
        OFXR_OptiScalerProviderIdentityV2 identity{};
        constexpr std::uint64_t required_capabilities =
            OFXR_OPTISCALER_CAP_DLSS_GUIDES_V2;
        bool compatible = false;
        try {
            compatible = activation != nullptr && negotiation != nullptr &&
                query_identity(provider, &identity) &&
                identity.struct_size >= sizeof(identity) &&
                identity.api_version == OFXR_PROVIDER_API_VERSION_V2 &&
                identity.magic == OFXR_OPTISCALER_PROVIDER_MAGIC_V2 &&
                (identity.capabilities & required_capabilities) ==
                    required_capabilities;
        } catch (...) {
            compatible = false;
        }
        if (compatible) {
            return Exports{retained, activation, negotiation};
        }
        FreeLibrary(retained);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<XrResult> negotiate(
    const XrNegotiateLoaderInfo* loader_info,
    const char* layer_name,
    XrNegotiateApiLayerRequest* layer_request) noexcept {
    auto exports = find_optiscaler();
    if (!exports) return std::nullopt;

    bool activated = false;
    try {
        int activation_result = 0;
        if (!set_active(exports->set_active, 1, &activation_result) ||
            activation_result == 0) {
            FreeLibrary(exports->module);
            return std::nullopt;
        }
        activated = true;

        XrResult result = XR_ERROR_INITIALIZATION_FAILED;
        if (!delegate_negotiation(
                exports->negotiate, loader_info, layer_name, layer_request,
                &result) || XR_FAILED(result)) {
            int ignored = 0;
            (void)set_active(exports->set_active, 0, &ignored);
            FreeLibrary(exports->module);
            return std::nullopt;
        }

        ::xrfg::set_optiscaler_embedded_delegation(true);
        return result;
    } catch (...) {
        if (activated) {
            int ignored = 0;
            (void)set_active(exports->set_active, 0, &ignored);
        }
        FreeLibrary(exports->module);
        return std::nullopt;
    }
}

}  // namespace optiscaler_bootstrap

constexpr char kLayerName[] = "XR_APILAYER_XRFrameBridge_diagnostic";
constexpr XrVersion kLayerApiVersion = XR_MAKE_VERSION(1, 0, 0);
constexpr XrDuration kGenerationCooldownDuration = 1'000'000'000;
// Consecutive submissions one scanout apart before any phase correction is
// allowed to run. Phase means nothing until the rate is right: a grid that is
// skipping slots has no stable phase to correct towards, and correcting one
// anyway drives a feedback loop - see the comments at both correction sites.
// Eight is a quarter of a second at 90 Hz.
constexpr std::uint32_t kPhaseCorrectionGridStreak = 8;
constexpr auto kStructuralQuarantineDuration = std::chrono::seconds(1);
// Application frames after which a session counts as established even though
// no XR_SESSION_STATE_VISIBLE was ever seen, so the delivery connection may
// open. The state transition is the real signal; this only covers a runtime
// that gives the layer no xrPollEvent to read it from, where waiting for a
// state that can never arrive would silently leave the process with no
// delivery interface and no measured pacing for its whole life. A hundred
// frames is about a second at 90 Hz, and the probe sessions this gate exists
// to exclude submit one.
constexpr std::uint32_t kEstablishedApplicationFrames = 100;

template <typename Handle>
[[nodiscard]] std::uint64_t handle_value(Handle handle) noexcept {
    if constexpr (std::is_pointer_v<Handle>) {
        return static_cast<std::uint64_t>(
            reinterpret_cast<std::uintptr_t>(handle));
    } else {
        return static_cast<std::uint64_t>(handle);
    }
}

[[nodiscard]] std::filesystem::path current_layer_directory() noexcept {
    try {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&current_layer_directory),
                &module)) {
            return {};
        }
        std::array<wchar_t, 32768> path{};
        const DWORD length = GetModuleFileNameW(
            module, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0 || length >= path.size()) {
            return {};
        }
        return std::filesystem::path(path.data()).parent_path();
    } catch (...) {
        return {};
    }
}

[[nodiscard]] std::uint64_t optical_flow_configuration_code(
    xrfg::D3D12OpticalFlowBackend backend,
    const xrfg::D3D12NvidiaOpticalFlowOptions& options) noexcept {
    if (backend != xrfg::D3D12OpticalFlowBackend::nvidia) {
        return 0;
    }
    std::uint64_t code = 2;
    if (options.preset == xrfg::D3D12NvidiaPerformancePreset::slow) {
        code = 1;
    } else if (options.preset == xrfg::D3D12NvidiaPerformancePreset::fast) {
        code = 3;
    }
    std::uint64_t scale_code = 0;
    if (options.input_scale ==
        xrfg::D3D12NvidiaInputScale::three_quarter) {
        scale_code = 0x10000U;
    } else if (options.input_scale == xrfg::D3D12NvidiaInputScale::half) {
        scale_code = 0x20000U;
    }
    return code | (options.bidirectional ? 0x100U : 0U) | scale_code;
}

// The runtime's Vulkan entry points, by the names the layer gives them. The
// enable2 variants share the signatures of the originals.
using PFN_GetVulkanExtensions = PFN_xrGetVulkanInstanceExtensionsKHR;
using PFN_CreateVulkanInstance = PFN_xrCreateVulkanInstanceKHR;
using PFN_CreateVulkanDevice = PFN_xrCreateVulkanDeviceKHR;
using PFN_GetVulkanGraphicsDevice = PFN_xrGetVulkanGraphicsDeviceKHR;
using PFN_GetVulkanGraphicsDevice2 = PFN_xrGetVulkanGraphicsDevice2KHR;
using PFN_GetVulkanGraphicsRequirements = PFN_xrGetVulkanGraphicsRequirementsKHR;

struct VulkanNegotiationDispatch {
    PFN_GetVulkanExtensions get_instance_extensions{};
    PFN_GetVulkanExtensions get_device_extensions{};
    PFN_CreateVulkanInstance create_instance{};
    PFN_CreateVulkanDevice create_device{};
    PFN_GetVulkanGraphicsDevice get_graphics_device{};
    PFN_GetVulkanGraphicsDevice2 get_graphics_device2{};
    PFN_GetVulkanGraphicsRequirements get_graphics_requirements{};
    PFN_GetVulkanGraphicsRequirements get_graphics_requirements2{};
};

// The Vulkan extensions an interop with D3D12 would need, as bits; the
// numbering is the one BridgeFlightOperation::vulkan_negotiation documents.
[[nodiscard]] std::uint64_t vulkan_interop_extension_bit(
    std::string_view name) noexcept {
    constexpr std::array<std::string_view, 11> kNames{
        "VK_KHR_external_memory_win32",
        "VK_KHR_external_semaphore_win32",
        "VK_KHR_external_memory",
        "VK_KHR_external_semaphore",
        "VK_KHR_timeline_semaphore",
        "VK_KHR_dedicated_allocation",
        "VK_KHR_get_memory_requirements2",
        "VK_KHR_win32_keyed_mutex",
        "VK_KHR_external_memory_capabilities",
        "VK_KHR_external_semaphore_capabilities",
        "VK_KHR_get_physical_device_properties2",
    };
    for (std::size_t index = 0; index < kNames.size(); ++index) {
        if (name == kNames[index]) {
            return 1ULL << index;
        }
    }
    return 0;
}

struct VulkanExtensionSummary {
    std::uint64_t count{};
    std::uint64_t bits{};
};

// The runtime's answer to xrGetVulkan*ExtensionsKHR: one space-separated
// string.
[[nodiscard]] VulkanExtensionSummary summarize_vulkan_extension_string(
    std::string_view list) noexcept {
    VulkanExtensionSummary summary{};
    std::size_t start = 0;
    while (start < list.size()) {
        const std::size_t end = list.find(' ', start);
        const std::string_view name = list.substr(
            start,
            end == std::string_view::npos ? list.size() - start : end - start);
        if (!name.empty()) {
            ++summary.count;
            summary.bits |= vulkan_interop_extension_bit(name);
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return summary;
}

[[nodiscard]] VulkanExtensionSummary summarize_vulkan_extension_array(
    const char* const* names,
    std::uint32_t count) noexcept {
    VulkanExtensionSummary summary{};
    if (names == nullptr) {
        return summary;
    }
    for (std::uint32_t index = 0; index < count; ++index) {
        if (names[index] != nullptr) {
            ++summary.count;
            summary.bits |= vulkan_interop_extension_bit(names[index]);
        }
    }
    return summary;
}

[[nodiscard]] std::uint64_t pack_negotiation_results(
    XrResult xr_result,
    VkResult vk_result) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(xr_result))
            << 32) |
        static_cast<std::uint32_t>(vk_result);
}

void log_vulkan_negotiation(
    std::int64_t selector,
    std::uint64_t a,
    std::uint64_t b = 0,
    std::uint64_t c = 0) noexcept {
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::vulkan_negotiation, selector, a, b, c);
}

// Whether the application's Vulkan device can take part in a D3D12 interop,
// asked of the device itself: with XR_KHR_vulkan_enable the application
// creates the device, so the list it was handed says what it was asked to
// enable, not what it did. A device returns no entry point for a command of
// an extension it did not enable.
//   11  a= commands the device returned: bit 0 vkGetMemoryWin32HandleKHR,
//       1 vkGetSemaphoreWin32HandleKHR, 2 vkImportSemaphoreWin32HandleKHR,
//       3 vkGetSemaphoreCounterValueKHR, 4 vkGetSemaphoreCounterValue
//   12  a= the same interop extension bits, for what the physical device
//       supports at all; b= how many device extensions it lists
void probe_vulkan_interop_support(
    const XrGraphicsBindingVulkanKHR& binding) noexcept {
    try {
        const HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
        if (vulkan == nullptr || binding.device == VK_NULL_HANDLE) {
            log_vulkan_negotiation(11, 0, 0, 1);
            return;
        }
        const auto get_device_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
            GetProcAddress(vulkan, "vkGetDeviceProcAddr"));
        const auto get_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            GetProcAddress(vulkan, "vkGetInstanceProcAddr"));
        if (get_device_proc != nullptr) {
            constexpr std::array<const char*, 5> kCommands{
                "vkGetMemoryWin32HandleKHR",
                "vkGetSemaphoreWin32HandleKHR",
                "vkImportSemaphoreWin32HandleKHR",
                "vkGetSemaphoreCounterValueKHR",
                "vkGetSemaphoreCounterValue",
            };
            std::uint64_t live = 0;
            for (std::size_t index = 0; index < kCommands.size(); ++index) {
                if (get_device_proc(binding.device, kCommands[index]) != nullptr) {
                    live |= 1ULL << index;
                }
            }
            log_vulkan_negotiation(11, live);
        }
        if (get_instance_proc != nullptr && binding.instance != VK_NULL_HANDLE &&
            binding.physicalDevice != VK_NULL_HANDLE) {
            const auto enumerate =
                reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
                    get_instance_proc(
                        binding.instance, "vkEnumerateDeviceExtensionProperties"));
            std::uint32_t extension_count = 0;
            if (enumerate != nullptr &&
                enumerate(binding.physicalDevice, nullptr, &extension_count,
                          nullptr) == VK_SUCCESS &&
                extension_count > 0) {
                std::vector<VkExtensionProperties> extensions(extension_count);
                if (enumerate(binding.physicalDevice, nullptr, &extension_count,
                              extensions.data()) >= VK_SUCCESS) {
                    std::uint64_t supported = 0;
                    for (std::uint32_t index = 0; index < extension_count; ++index) {
                        supported |= vulkan_interop_extension_bit(
                            extensions[index].extensionName);
                    }
                    log_vulkan_negotiation(12, supported, extension_count);
                }
            }
        }
    } catch (...) {
    }
}

struct Dispatch {
    PFN_xrGetInstanceProcAddr get_instance_proc_addr{};
    // The D3D11 bridge (SessionState::d3d11_bridge): set when the ini asks
    // for it, the application enabled XR_KHR_D3D11_enable, and the layer
    // could add XR_KHR_D3D12_enable to the instance. The runtime's D3D12
    // requirements call has to be made before a D3D12 session is created.
    bool d3d11_bridge{};
    PFN_xrGetD3D12GraphicsRequirementsKHR get_d3d12_graphics_requirements{};
    PFN_xrDestroyInstance destroy_instance{};
    PFN_xrCreateSession create_session{};
    PFN_xrDestroySession destroy_session{};
    PFN_xrBeginSession begin_session{};
    PFN_xrEndSession end_session{};
    PFN_xrWaitFrame wait_frame{};
    PFN_xrBeginFrame begin_frame{};
    PFN_xrEndFrame end_frame{};
    PFN_xrCreateSwapchain create_swapchain{};
    PFN_xrDestroySwapchain destroy_swapchain{};
    PFN_xrEnumerateSwapchainImages enumerate_swapchain_images{};
    PFN_xrAcquireSwapchainImage acquire_swapchain_image{};
    PFN_xrWaitSwapchainImage wait_swapchain_image{};
    PFN_xrReleaseSwapchainImage release_swapchain_image{};
    // Best-effort: a runtime that does not expose it simply never has a space
    // destroyed underneath a queued submission through this layer.
    PFN_xrDestroySpace destroy_space{};
    // Best-effort, like destroy_space above. The layer does not act on events
    // and never consumes one; it records session state transitions so a
    // capture can say whether the runtime stopped asking for frames, and why.
    PFN_xrPollEvent poll_event{};
    // DCS VR Control (0008): XR_KHR_visibility_mask, best effort. Added to
    // the instance by the layer (`visibility_mask_added`, when the runtime
    // lists it and the application did not ask for it; its change events
    // are then the layer's alone) or enabled by the application. Each change
    // event moves `visibility_mask_version`, and sessions fetch the masks
    // again (refresh_visibility_masks).
    PFN_xrGetVisibilityMaskKHR get_visibility_mask{};
    bool visibility_mask_added{};
    std::atomic<std::uint32_t> visibility_mask_version{1};
    // Vulkan negotiation, forwarded unchanged and only recorded: see
    // BridgeFlightOperation::vulkan_negotiation.
    VulkanNegotiationDispatch vulkan{};
    bool steamvr_runtime{};
    XrVersion runtime_version{};
    std::string runtime_name;
};

[[nodiscard]] std::uint64_t runtime_name_hash(
    std::string_view name) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char character : name) {
        hash ^= character;
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct GeneratedFrameEndInfo;
struct SwapchainState; // DCS VR Control (0008)

struct PresenterSubmission {
    std::uint64_t sequence{};
    std::shared_ptr<GeneratedFrameEndInfo> owned_frame;
    const XrFrameEndInfo* borrowed_frame{};
    XrResult result{XR_SUCCESS};
    bool completed{};
    // When the application handed it over. The deeper pipeline holds a
    // synthetic until it has been queued for a whole display period.
    std::chrono::steady_clock::time_point queued_at{};
    // app_release_counter at the application's xrEndFrame for this frame;
    // see join_runtime_queue_to_application.
    std::uint64_t app_release_value{};
    // DCS Control (0048): the frame record of the application frame that
    // queued it (SessionState::frame_record_end), 0 none.
    std::uint64_t frame_record{};
};

struct ProjectionLayerSnapshot {
    std::uint32_t layer_index{};
    XrCompositionLayerFlags layer_flags{};
    XrSpace space{XR_NULL_HANDLE};
    std::vector<XrCompositionLayerProjectionView> views;
};

struct ProjectionSnapshot {
    XrTime display_time{};
    XrEnvironmentBlendMode environment_blend_mode{};
    std::vector<ProjectionLayerSnapshot> layers;
    // DCS Control (0029): when the once-per-pair hold released the
    // application to start this frame (steady clock, ns; 0 not known), for
    // xrfg::latency::measured_interpolation_fraction.
    std::int64_t released_at_ns{};
    // DCS Control (0057): 0037's content_ns and 0039's slot_content_ns are
    // gone with their keys.
    // DCS Control (0040): the frame's own cadence (presenter frames it was
    // held for: frames_per_frame), 0 not known; the next frame's measured
    // fraction compares the release interval with it.
    std::uint32_t frames{};
};

struct ProjectionViewReference {
    std::size_t projection_index{};
    std::size_t view_index{};
};

struct ProjectionResourceMapping {
    XrSwapchain application_swapchain{XR_NULL_HANDLE};
    // Canonical logical views for this resource. Ordinarily there is one per
    // array slice; UEVR Native Stereo may instead submit two non-overlapping
    // eye viewports in one physical slice.
    std::vector<ProjectionViewReference> views;
};

enum class ProjectionMappingReason : std::int64_t {
    ready = 0,
    no_projection_views = 1,
    unknown_swapchain = 2,
    unsupported_array_size = 3,
    zero_resource_extent = 4,
    array_slice_out_of_range = 5,
    negative_subimage_offset = 6,
    nonpositive_subimage_extent = 7,
    subimage_out_of_bounds = 8,
    missing_array_slice = 9,
    exception = 10,
    unsupported_view_layout = 11,
};

struct ProjectionMappingResult {
    std::vector<ProjectionResourceMapping> mappings;
    ProjectionMappingReason reason{ProjectionMappingReason::exception};
    std::uint64_t detail{};

    [[nodiscard]] bool ready() const noexcept {
        return reason == ProjectionMappingReason::ready && !mappings.empty();
    }
};

enum class SessionGraphicsBinding : std::int64_t {
    none = 0,
    d3d11 = 1,
    d3d12 = 2,
    vulkan = 3,
    opengl = 4,
};

struct PendingApplicationFrame {
    XrTime display_time{};
    XrDuration display_period{};
    // DCS Control (0032): under adaptive cadence (`cadence`), the frame's
    // own cadence - its synthetics plus one, 1 at 1X - fixed at its
    // xrWaitFrame, and the interval it was told since the frame before, in
    // whole periods (more than its cadence: a lost slot carried, a late
    // frame). 0 otherwise.
    std::uint32_t frames{};
    std::uint32_t told_periods{};
    bool cadence{};
    // DCS Control (0057): 0037's wait_returned_ns is gone with its key.
    // DCS Control (0063): the resync offset it was told with, in periods
    // (CadenceTimeResync::periods_for at its xrWaitFrame), for observe.
    std::int64_t resync_periods{};
};

enum class GenerationQuarantineReason : std::int64_t {
    swapchain_created = 1,
    swapchain_destroyed = 2,
    d3d11_images_changed = 3,
    d3d12_images_changed = 4,
    projection_changed = 6,
    projection_mapping_failed = 7,
    generation_prepare_failed = 8,
    generated_end_info_failed = 9,
    presenter_composition_failed = 10,
    downstream_end_failed = 11,
    vulkan_images_changed = 12,
};

// Windows 10 1803 and later. Declared here so the layer still builds against
// an SDK that predates it; the create call degrades to a coarse timer.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// Diagnostic only, and only with logging on. Measures when the application's
// own queue gets past the join a hand-over queues on it.
//
// On a native D3D12 session the runtime orders its use of a private image
// against the application's queue, so an image is only ready, as the
// compositor sees it, once that queue has executed the join - which sits
// behind whatever the game had already queued. The synthesis fence says when
// the pixels exist; nothing said when the runtime could see them. The
// presenter signals `fence` on the application's queue straight after the
// join and records it (913); this thread timestamps each value as it
// completes (914). Values complete in order on one queue, so it waits for
// them one at a time.
struct JoinProbe {
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    HANDLE event{};
    std::thread thread;
    std::mutex mutex;
    std::condition_variable condition;
    std::uint64_t signaled{};
    bool stop{};

    JoinProbe() = default;
    JoinProbe(const JoinProbe&) = delete;
    JoinProbe& operator=(const JoinProbe&) = delete;

    ~JoinProbe() {
        {
            std::scoped_lock lock(mutex);
            stop = true;
        }
        condition.notify_all();
        if (event != nullptr) {
            SetEvent(event);
        }
        if (thread.joinable()) {
            thread.join();
        }
        if (event != nullptr) {
            CloseHandle(event);
        }
    }

    void run() noexcept {
        try {
            std::uint64_t waited = 0;
            for (;;) {
                std::uint64_t target = 0;
                {
                    std::unique_lock lock(mutex);
                    condition.wait(
                        lock, [&] { return stop || signaled > waited; });
                    if (stop) {
                        return;
                    }
                    target = waited + 1;
                }
                std::uint64_t completed = fence->GetCompletedValue();
                if (completed == std::numeric_limits<std::uint64_t>::max()) {
                    return; // Device removed: nothing further will complete.
                }
                if (completed < target) {
                    if (FAILED(fence->SetEventOnCompletion(target, event))) {
                        return;
                    }
                    WaitForSingleObject(event, INFINITE);
                    {
                        std::scoped_lock lock(mutex);
                        if (stop) {
                            return;
                        }
                    }
                    completed = fence->GetCompletedValue();
                    if (completed == std::numeric_limits<std::uint64_t>::max()) {
                        return;
                    }
                    if (completed < target) {
                        continue; // A stale wake; re-arm for the same value.
                    }
                }
                // Several may have completed together; stamp each.
                for (std::uint64_t value = target; value <= completed; ++value) {
                    {
                        std::scoped_lock lock(mutex);
                        if (value > signaled) {
                            break;
                        }
                    }
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::presenter_vsync_lock,
                        914,
                        value,
                        0,
                        0);
                    waited = value;
                }
            }
        } catch (...) {
        }
    }
};

[[nodiscard]] xrfg::latency::Nanoseconds steady_nanoseconds(
    std::chrono::steady_clock::time_point at) noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        at.time_since_epoch()).count();
}

// DCS Control (0048): a span of QueryPerformanceCounter ticks in
// microseconds, for the per-real-frame records (0 for a negative span).
[[nodiscard]] std::uint64_t frame_record_microseconds(std::int64_t ticks) noexcept {
    static const std::int64_t frequency = [] {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) ? value.QuadPart : 0;
    }();
    if (ticks <= 0 || frequency <= 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(
        ticks / frequency * 1000000 + ticks % frequency * 1000000 / frequency);
}

[[nodiscard]] std::int64_t frame_record_counter() noexcept {
    LARGE_INTEGER now{};
    return QueryPerformanceCounter(&now) ? now.QuadPart : 0;
}

// DCS VR Control (0004): one application frame's first synthetic in 3X off
// SteamVR - when it was written (the readiness probe) and when it was handed
// to the runtime (the presenter) - for the release delay's slack test; see
// xrfg::latency::observe_triple_slack. Whichever side comes second reports
// handed minus written, once, into the session's TripleSlackSink, tagged
// with the tuner epoch it was made under so that a sample from before a
// reset is not judged after it.
struct LeadReadiness {
    std::uint32_t epoch{};
    std::atomic<std::int64_t> ready_ns{-1};
    std::atomic<std::int64_t> handed_ns{-1};
    std::atomic<bool> reported{false};
    // DCS VR Control (0006): how long after its slot's wait returned it was
    // handed over; stored before handed_ns. A late hand-over is late however
    // early it was written (xrfg::latency::lead_slack_with_lateness).
    std::atomic<std::int64_t> wait_to_handed_ns{0};
};

struct TripleSlackSink {
    // DCS VR Control (0009): with whether the first synthetic was handed
    // over late (xrfg::latency::submission_late), for the deeper pipeline.
    struct Sample {
        std::uint32_t epoch{};
        std::int64_t slack{};
        bool handed_late{};
    };
    std::mutex mutex;
    std::vector<Sample> samples;
};

void report_lead_slack(LeadReadiness& lead, TripleSlackSink& sink) noexcept {
    const std::int64_t ready = lead.ready_ns.load();
    const std::int64_t handed = lead.handed_ns.load();
    if (ready < 0 || handed < 0 || lead.reported.exchange(true)) {
        return;
    }
    try {
        std::scoped_lock lock(sink.mutex);
        // Drained every presenter cycle; a bound only against a presenter
        // that has stopped.
        if (sink.samples.size() < 256) {
            sink.samples.push_back(TripleSlackSink::Sample{
                lead.epoch,
                xrfg::latency::lead_slack_with_lateness(
                    handed - ready, lead.wait_to_handed_ns.load()),
                xrfg::latency::submission_late(lead.wait_to_handed_ns.load())});
        }
    } catch (...) {
    }
}

// DCS VR Control: when each application frame's first synthetic was actually
// written. The layer has the fence that says so (the one the presenter
// polls), but nothing waits on it: the presenter only looks at the moment it
// hands a frame over. This thread waits on it, frame by frame, and reports
// (0004) the moment to the frame's LeadReadiness for the 3X release delay,
// and under adaptive 2X/3X the frame's pipeline latency - from its release by
// the once-per-pair hold to that moment - to the controller, where it is
// diagnostic and the fallback for frames with no GPU figure. One event, one
// wait at a time; a frame whose fence does not complete within a second is
// dropped, and a device removed ends nothing but that frame's sample.
struct ReadinessProbe {
    struct Item {
        std::vector<Microsoft::WRL::ComPtr<ID3D12Fence>> fences;
        std::vector<std::uint64_t> values;
        std::chrono::steady_clock::time_point released_at{};
        bool report_latency{};
        std::shared_ptr<LeadReadiness> lead;
        // DCS Control (0048): the frame record this pair belongs to and its
        // xrEndFrame entry (QPC), for the frame_gpu record; 0 none.
        std::uint64_t frame_record{};
        std::int64_t frame_record_qpc{};
    };

    ReadinessProbe(
        std::mutex& sink_mutex,
        xrfg::latency::AdaptiveFrameGenController& sink,
        TripleSlackSink& slack_sink)
        : sink_mutex_(&sink_mutex), sink_(&sink), slack_sink_(&slack_sink) {
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event_ != nullptr) {
            try {
                thread_ = std::thread([this] { run(); });
            } catch (...) {
            }
        }
    }
    ReadinessProbe(const ReadinessProbe&) = delete;
    ReadinessProbe& operator=(const ReadinessProbe&) = delete;

    ~ReadinessProbe() {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        condition_.notify_all();
        if (event_ != nullptr) {
            SetEvent(event_);
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        if (event_ != nullptr) {
            CloseHandle(event_);
        }
    }

    void submit(Item item) noexcept {
        try {
            if (!thread_.joinable() || item.fences.empty()) {
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                // Never a backlog: a probe that falls behind reports late.
                constexpr std::size_t kMaximumItems = 8;
                while (items_.size() >= kMaximumItems) {
                    items_.pop_front();
                }
                items_.push_back(std::move(item));
            }
            condition_.notify_one();
        } catch (...) {
        }
    }

private:
    void run() noexcept {
        try {
            for (;;) {
                Item item;
                {
                    std::unique_lock lock(mutex_);
                    condition_.wait(
                        lock, [&] { return stop_ || !items_.empty(); });
                    if (stop_) {
                        return;
                    }
                    item = std::move(items_.front());
                    items_.pop_front();
                }
                bool complete = true;
                for (std::size_t index = 0;
                     complete && index < item.fences.size(); ++index) {
                    ID3D12Fence* fence = item.fences[index].Get();
                    const std::uint64_t value = item.values[index];
                    for (;;) {
                        const std::uint64_t completed = fence->GetCompletedValue();
                        if (completed == std::numeric_limits<std::uint64_t>::max()) {
                            complete = false;
                            break;
                        }
                        if (completed >= value) {
                            break;
                        }
                        if (FAILED(fence->SetEventOnCompletion(value, event_))) {
                            complete = false;
                            break;
                        }
                        const DWORD waited = WaitForSingleObject(event_, 1'000);
                        {
                            std::scoped_lock lock(mutex_);
                            if (stop_) {
                                return;
                            }
                        }
                        if (waited != WAIT_OBJECT_0) {
                            complete = false;
                            break;
                        }
                    }
                }
                // DCS Control (0048): the frame_gpu record, complete or not.
                if (item.frame_record != 0) {
                    const std::int64_t done = frame_record_counter();
                    xrfg::bridge_flight_logger().timed_event(
                        xrfg::BridgeFlightOperation::frame_gpu,
                        static_cast<std::int64_t>(item.frame_record),
                        frame_record_microseconds(done - item.frame_record_qpc),
                        static_cast<std::uint64_t>(done),
                        item.fences.size(),
                        complete ? 0U : 1U);
                }
                if (!complete) {
                    continue;
                }
                const auto ready = std::chrono::steady_clock::now();
                if (item.lead) {
                    item.lead->ready_ns = steady_nanoseconds(ready);
                    report_lead_slack(*item.lead, *slack_sink_);
                }
                if (item.report_latency) {
                    const auto latency = std::chrono::duration_cast<
                        std::chrono::nanoseconds>(ready - item.released_at).count();
                    std::scoped_lock lock(*sink_mutex_);
                    sink_->add_latency(steady_nanoseconds(ready), latency);
                }
            }
        } catch (...) {
        }
    }

    std::mutex* sink_mutex_{};
    xrfg::latency::AdaptiveFrameGenController* sink_{};
    TripleSlackSink* slack_sink_{};
    HANDLE event_{};
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<Item> items_;
    bool stop_{};
};

// DCS VR Control (0004): how long the calling thread has spent blocked in
// the layer - its xrWaitFrame, xrBeginFrame and swapchain acquire/wait calls
// whole, and inside xrEndFrame the presenter's capacity bound, the
// once-per-frame hold with its release delay, and the waits for a submission
// or for the queue to drain. Adaptive 2X/3X takes it from the thread that
// calls xrEndFrame, once a frame, to tell the application's own CPU time from
// the time the layer's pacing held it. This per-thread sum is only the
// xrEndFrame thread's own; since 0007 the holds of every thread are also kept
// as intervals (g_blocked_log below) and a hold on another thread - DCS
// World's wait thread - counts where it delayed the frame, i.e. before its
// xrBeginFrame (see sample_application_throughput). DCS Control (0016):
// comment brought up to date.
thread_local std::int64_t t_application_blocked_ns = 0;
// DCS Control (0048): the same holds, summed for good (never taken back),
// for the frame_hold record's pacing share: the difference across one
// xrEndFrame.
thread_local std::int64_t t_frame_hold_pacing_ns = 0;

// DCS VR Control (0007): and every such hold, on whichever application
// thread, as an interval: a hold on the wait thread before the render thread
// begins its frame delays the frame as much as one on the render thread does.
// See xrfg::latency::BlockedIntervalLog for how a frame's share is taken.
// Process-wide, as the thread-local above is: holds name no session.
std::mutex g_blocked_mutex;
xrfg::latency::BlockedIntervalLog g_blocked_log;

struct ApplicationBlockedScope {
    std::chrono::steady_clock::time_point started{std::chrono::steady_clock::now()};
    ApplicationBlockedScope() = default;
    ApplicationBlockedScope(const ApplicationBlockedScope&) = delete;
    ApplicationBlockedScope& operator=(const ApplicationBlockedScope&) = delete;
    ~ApplicationBlockedScope() {
        const auto ended = std::chrono::steady_clock::now();
        const std::int64_t held = std::chrono::duration_cast<std::chrono::nanoseconds>(
            ended - started).count();
        t_application_blocked_ns += held;
        t_frame_hold_pacing_ns += held; // DCS Control (0048)
        try {
            std::scoped_lock lock(g_blocked_mutex);
            g_blocked_log.add(
                GetCurrentThreadId(),
                steady_nanoseconds(started),
                steady_nanoseconds(ended));
        } catch (...) {
        }
    }
};

// DCS VR Control (0004): adaptive 2X/3X's throughput evidence per
// application frame; see sample_application_throughput. The application's
// xrEndFrame thread only.
struct ApplicationThroughput {
    std::chrono::steady_clock::time_point last_entry{};
    std::unique_ptr<xrfg::FrameGpuTimer> gpu_timer;
    bool gpu_timer_tried{};
    // 1: D3D11 context bracket, 2: D3D12 queue bracket, 0: none.
    std::uint32_t gpu_source{};
    std::int64_t last_gpu_app_ns{-1};
    std::chrono::steady_clock::time_point last_gpu_at{};
    // The layer's own GPU time per frame, averaged over the last frames:
    // synthesis and copy timings are harvested in bursts.
    std::array<std::int64_t, 8> layer_ring{};
    // DCS Control (0032): of it, synthesis alone (what 1X frees), averaged
    // the same way.
    std::array<std::int64_t, 8> synthesis_ring{};
    // DCS VR Control (0006): the optical-flow engine waits, averaged the same
    // way; logged, never judged.
    std::array<std::int64_t, 8> optical_flow_ring{};
    std::size_t layer_next{};
    std::size_t layer_filled{};
    // For adaptive_throughput result=2: the two GPU parts per frame (and,
    // 0006, the optical-flow waits for result=3).
    struct Part {
        std::int64_t at{};
        std::int64_t app{-1};
        std::int64_t layer{-1};
        std::int64_t optical_flow{-1};
        // DCS VR Control (0007): the 0004 figures, logged beside the
        // corrected ones (adaptive_throughput result=4), and the holds on
        // other threads the corrected CPU figure subtracts as well.
        std::int64_t cpu_old{-1};
        std::int64_t gpu_old{-1};
        std::int64_t other_blocked{-1};
    };
    std::array<Part, 128> parts{};
    std::size_t parts_next{};
    // DCS VR Control (0007): where the judged GPU figure came from: 3 the
    // OS scheduler's busy time, otherwise gpu_source's bracket.
    std::uint32_t judged_gpu_source{};
    // The GPU's load as last read (fractions of wall time), for result=5.
    double process_load{-1.0};
    double adapter_load{-1.0};
};

// p90s of the GPU parts over (now - span, now], for adaptive_throughput: the
// application's, the layer's shader work, and (0006) the optical-flow waits.
struct ThroughputPartP90s {
    std::int64_t app{-1};
    std::int64_t layer{-1};
    std::int64_t optical_flow{-1};
    // DCS VR Control (0007).
    std::int64_t cpu_old{-1};
    std::int64_t gpu_old{-1};
    std::int64_t other_blocked{-1};
};

[[nodiscard]] ThroughputPartP90s throughput_part_p90s(
    const ApplicationThroughput& throughput,
    std::int64_t now,
    std::int64_t span) noexcept {
    std::array<std::int64_t, 128> app{};
    std::array<std::int64_t, 128> layer{};
    std::array<std::int64_t, 128> optical_flow{};
    std::array<std::int64_t, 128> cpu_old{};
    std::array<std::int64_t, 128> gpu_old{};
    std::array<std::int64_t, 128> other_blocked{};
    std::size_t app_n = 0;
    std::size_t layer_n = 0;
    std::size_t optical_flow_n = 0;
    std::size_t cpu_old_n = 0;
    std::size_t gpu_old_n = 0;
    std::size_t other_blocked_n = 0;
    for (const auto& part : throughput.parts) {
        if (part.at <= now - span || part.at > now) {
            continue;
        }
        if (part.cpu_old >= 0) {
            cpu_old[cpu_old_n++] = part.cpu_old;
        }
        if (part.gpu_old >= 0) {
            gpu_old[gpu_old_n++] = part.gpu_old;
        }
        if (part.other_blocked >= 0) {
            other_blocked[other_blocked_n++] = part.other_blocked;
        }
        if (part.app >= 0) {
            app[app_n++] = part.app;
        }
        if (part.layer >= 0) {
            layer[layer_n++] = part.layer;
        }
        if (part.optical_flow >= 0) {
            optical_flow[optical_flow_n++] = part.optical_flow;
        }
    }
    const auto p90 = [](std::array<std::int64_t, 128>& values, std::size_t n) {
        if (n == 0) {
            return std::int64_t{-1};
        }
        std::sort(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(n));
        const std::size_t rank = (n * 9 + 9) / 10;
        return values[std::max<std::size_t>(rank, 1) - 1];
    };
    return {p90(app, app_n), p90(layer, layer_n),
            p90(optical_flow, optical_flow_n),
            p90(cpu_old, cpu_old_n), p90(gpu_old, gpu_old_n),
            p90(other_blocked, other_blocked_n)};
}

struct SessionState {
    explicit SessionState(std::shared_ptr<Dispatch> next_dispatch)
        : dispatch(std::move(next_dispatch)), manual_control(current_layer_directory()) {}

    ~SessionState() {
        // Its thread reports into adaptive_controller; stop it first.
        readiness_probe.reset();
        gpu_stats.reset(); // DCS VR Control (0007)
        live_ini.reset(); // DCS Control (0066): its thread stopped and joined
        xrfg::embedded::detach(control_id);
        if (presenter_pace_timer != nullptr) {
            CloseHandle(presenter_pace_timer);
        }
        // DCS Control (0059).
        if (presenter_one_timer != nullptr) {
            CloseHandle(presenter_one_timer);
        }
        if (presenter_frame_event != nullptr) {
            CloseHandle(presenter_frame_event);
        }
        if (application_release_timer != nullptr) {
            CloseHandle(application_release_timer);
        }
    }

    SessionState(const SessionState&) = delete;
    SessionState& operator=(const SessionState&) = delete;

    std::shared_ptr<Dispatch> dispatch;
    xrfg::implicit_layer::ManualArmControl manual_control;
    std::uint64_t control_id{xrfg::embedded::attach()};
    // DCS Control (0066): follows ofxr_bridge.ini's optical flow keys while
    // the session runs (made at xrCreateSession, before the first snapshot).
    std::unique_ptr<xrfg::embedded::LiveIniWatcher> live_ini;
    std::uint64_t control_revision{}; // frame_call_mutex
    bool control_reconfigure_required{};
    std::atomic<bool> menu_enabled{true};
    std::atomic<bool> generation_steady_state_established{false};
    bool manual_stop_applied{}; // frame_call_mutex; terminal for this XrSession.
    std::unique_ptr<xrfg::OpenXrFpsOverlay> fps_overlay;
    // Owned here rather than by the overlay because the presenter reads the
    // vsync anchor from the same connection. Null off SteamVR.
    std::unique_ptr<xrfg::SteamVrDelivery> steamvr_delivery;
    // The D3D11 bridge. The application bound D3D11; the runtime was handed
    // a D3D12 session on the layer's own device, so from here on the session
    // is a D3D12 one (graphics_binding, d3d12_device, d3d12_queue) and
    // d3d11_device stays null: no interop, no runtime-entry gate, no D3D11
    // work by the runtime on any thread. The application's device lives
    // here, for the per-swapchain shared textures it renders into
    // (D3D11BridgeSwapchain). Why: the NVIDIA D3D11 driver faults when the
    // runtime works the game's device from the presenter thread, and the
    // inline alternative is throttled by SteamVR; a runtime that only ever
    // sees D3D12 has neither problem. Capability bit 128.
    struct D3D11Bridge {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    };
    std::unique_ptr<D3D11Bridge> d3d11_bridge;
    // Set once a bridged swapchain took D3D11BridgePath::depth_private, so
    // xrEndFrame knows to look for depth information naming one. Never
    // cleared: a strip on a frame that names none is a cheap walk.
    std::atomic<bool> has_private_depth_swapchain{false};
    // DCS VR Control (0008): the session's bridged swapchains whose releases
    // copy into the runtime's images (every path but depth_private), kept at
    // their creation and destruction, so the per-frame deferral and catch-up
    // (update_bridged_copy_deferral, catch_up_bridged_copies) do not walk
    // every swapchain of every session under the global lock and allocate
    // each frame - and return at once when there are none. Weak: the
    // swapchain's own state owns its bridge.
    struct BridgedSwapchainEntry {
        XrSwapchain handle{XR_NULL_HANDLE};
        std::weak_ptr<xrfg::D3D11BridgeSwapchain> bridge;
        // DCS VR Control (0008): set for a lazy swapchain; see
        // SwapchainState::lazy.
        bool lazy{};
        std::weak_ptr<SwapchainState> lazy_state;
    };
    std::mutex bridged_swapchains_mutex;
    std::vector<BridgedSwapchainEntry> bridged_swapchains;
    std::atomic<std::uint32_t> bridged_copy_swapchains{0};
    // DCS VR Control (0008): `[ofxr] lazy_runtime_swapchains` and its
    // reclaim delay, read when the bridge is set up; and how many of the
    // session's swapchains are lazy now (the downstream translation's fast
    // path).
    bool lazy_runtime_swapchains{};
    std::chrono::milliseconds lazy_runtime_reclaim{5000};
    std::atomic<std::uint32_t> lazy_swapchain_count{0};
    // DCS VR Control (0008): the runtime's visibility mask per view of
    // view_configuration (the session's primary one), as tangent triangle
    // lists with the layer's margin (refresh_visibility_masks), and the
    // Dispatch::visibility_mask_version they were fetched at (0: not yet).
    std::mutex visibility_mask_mutex;
    XrViewConfigurationType view_configuration{XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
    std::array<std::vector<float>, 2> visibility_masks;
    std::uint32_t visibility_mask_fetched_version{};
    // DCS Control (0016): fetches at the current version that failed; the
    // version is latched only once both views came back, or after
    // kVisibilityMaskAttempts tries (then failed views draw unmasked).
    std::uint32_t visibility_mask_failures{};
    // Application frames submitted on this session, counted only until the
    // delivery connection is released. Guarded by frame_call_mutex.
    std::uint32_t application_frames_submitted{};
    // The offset from a real vsync that the schedule is held at. Learned from
    // wherever the existing servo had settled when the first anchor arrived,
    // never chosen: the lock's job is to stop the grid drifting away from the
    // scanout, not to decide where on the scanout it belongs. Guarded by
    // presenter_mutex.
    std::chrono::nanoseconds presenter_vsync_offset{};
    bool presenter_vsync_offset_valid{};
    // How far the last submission actually landed from the phase being held,
    // signed and taken the short way round. Written and read only by the
    // presenter thread, between measuring it and applying it a few lines later.
    std::chrono::nanoseconds presenter_landed_error{};
    // How much of the compositor's frame to leave in hand when a submission
    // lands. Fixed for the session and presenter thread only.
    //
    // This is clearance, not a deadline. The two halves of a pair go out one
    // scanout apart into compositor frames one scanout apart, so the margin is
    // the whole of the room they have: a pair that compresses by more than
    // this lands both halves inside one compositor frame, and the compositor
    // keeps only the later one. That is a cliff, not a slope - jitter under
    // the margin costs nothing at all and jitter over it costs a whole frame -
    // which is why the failure arrives suddenly rather than degrading.
    //
    // 3 ms because the runtime's own xrEndFrame is what injects that jitter,
    // and it was measured at p99 2.7 ms while delivery held 90 and p99 6.5 ms
    // while it fell to 40. The upper bound is the compositor's running start,
    // past which a submission is taken for the frame already being assembled
    // and about half are never scanned out; that bound was measured between
    // 4.0 and 5.0 ms across three titles on one machine, so 3 ms buys
    // clearance without approaching it.
    std::chrono::nanoseconds presenter_submit_margin{3'000'000};
    std::uint32_t presenter_vsync_tick{};
    // Serializes each generated synthetic/real frame pair atomically with
    // respect to application frame calls. A successful application wait owns
    // the next admission until its matching begin has been attempted, so a
    // pipelined second wait cannot overtake that begin and deadlock the runtime.
    std::mutex frame_call_mutex;
    std::condition_variable frame_call_condition;
    bool application_wait_pending_begin{};
    // Some applications run the next wait on a dedicated thread before the
    // current render thread ends its frame. Two consecutive overlaps select a
    // virtual application loop; the runtime-facing presenter then owns all
    // later physical frame cycles.
    bool application_frame_in_progress{};
    bool application_frame_has_overlapping_wait{};
    // A forwarded application xrWaitFrame has returned and the matching
    // xrBeginFrame has not reached the runtime. The runtime holds that frame
    // open and blocks every further xrWaitFrame until it is begun - SteamVR
    // did exactly that - so while this is set the layer must not issue a wait
    // of its own: not the inline second cycle, and not a presenter's first.
    // Only an inline session forwards waits; under the presenter every
    // application wait is virtual and this stays clear.
    bool runtime_frame_waited_unbegun{};
    // The inline second cycle took the application's held runtime frame for
    // itself (see submit_current_cycle's adopted frame), so the application's
    // next xrBeginFrame has to take a fresh xrWaitFrame from the runtime
    // first. Sessions that never take a presenter pipeline this way instead
    // of passing the frame through: DCS World issues its next wait before
    // the render thread begins, on every frame, and passing those through
    // meant generating nothing.
    bool application_begin_needs_wait{};
    std::uint32_t pipelined_wait_streak{};
    bool pipelined_presenter_mode{};
    bool pipelined_presenter_start_requested{};
    bool steamvr_presenter_start_requested{};
    // The application's D3D11 device was created
    // D3D11_CREATE_DEVICE_SINGLETHREADED - Unity's default. D3D11 then does
    // no locking of its own, and the runtime uses that device inside the
    // frame calls: SteamVR flushes the application's immediate context in
    // them. Made from a presenter thread, those calls race the application's
    // render thread on the device and deadlock inside the driver (seen on The
    // Forest through OpenComposite: the presenter in a SteamVR frame call
    // flushing the context while Unity's render thread sat in CreateBuffer,
    // both waiting on the same driver lock). The multithread protection the
    // interop turns on covers the immediate context, not the device, so it
    // cannot help. Such a session never promotes a presenter: every runtime
    // call stays on the application's own thread, and frames the application
    // pipelines pass through ungenerated. Fixed for the session. A Vulkan
    // session is the same case by construction; see presenter_forbidden.
    bool single_threaded_d3d11{};
    // The application's frame loop runs on two threads: xrWaitFrame has been
    // seen on a thread other than the one that calls xrEndFrame. Latched at
    // the first such wait, under frame_call_mutex. DCS World's shape. On a
    // D3D11 session it forbids the presenter; see presenter_forbidden.
    bool split_frame_loop{};
    DWORD application_end_thread_id{};
    XrFrameState last_inline_frame_state{XR_TYPE_FRAME_STATE};
    bool last_inline_frame_state_valid{};
    std::mutex mutex;
    std::mutex gpu_mutex;
    std::deque<PendingApplicationFrame> pending_frames;
    // DCS Control (0048): the per-real-frame records (`[diagnostics]
    // frame_records`). Each xrWaitFrame the layer returns leaves its display
    // time, return (QPC) and adaptive cadence in a small ring, without a
    // lock: xrEndFrame finds its own by the display time it submits (DCS
    // keeps two waits in flight, so the latest is not always it). A slot is
    // reused only 16 waits later, far beyond any frame still in flight.
    struct FrameRecordWait {
        std::atomic<XrTime> display_time{0};
        std::atomic<std::int64_t> returned_qpc{0};
        std::atomic<std::uint32_t> frames{0};
    };
    std::array<FrameRecordWait, 16> frame_record_waits{};
    std::atomic<std::uint32_t> frame_record_wait_next{0};
    // The frames counted so far and the last xrEndFrame entry (QPC); and the
    // frame being ended now, which the submissions it queues carry.
    std::atomic<std::uint64_t> frame_record_count{0};
    std::atomic<std::int64_t> frame_record_last_qpc{0};
    std::atomic<std::uint64_t> frame_record_end{0};
    std::atomic<std::int64_t> frame_record_end_qpc{0};
    std::optional<ProjectionSnapshot> previous_projection;
    XrTime generation_resume_display_time{};
    std::chrono::steady_clock::time_point generation_resume_wall_time{};
    XrDuration minimum_runtime_display_period{};
    // How long the runtime's own xrWaitFrame blocked, and how many consecutive
    // waits came back too quickly to have been pacing anything. This is what
    // the presenter's existence actually turns on; see
    // runtime_wait_lacks_pacing.
    std::chrono::steady_clock::duration last_application_wait_elapsed{};
    std::uint32_t unpaced_wait_streak{};
    // Consecutive pairs whose two frames left the layer close enough together
    // to land in one scanout window - see inline_pair_lands_in_one_scanout.
    std::uint32_t bunched_pair_streak{};
    std::uint32_t steamvr_throttled_wait_streak{};
    // Consecutive application frames the layer could not generate from. A
    // single one says nothing - the frame passes through and the next one
    // usually pairs - so the presenter is only demoted once they run together.
    std::uint32_t generation_failure_streak{};
    xrfg::D3D12OpticalFlowBackend optical_flow_backend{
        xrfg::D3D12OpticalFlowBackend::fidelity_fx};
    // NVIDIA optical flow failed to initialise on this session - no
    // nvofapi64.dll on an AMD or Intel machine, or an NVIDIA GPU without the
    // optical-flow hardware - and FidelityFX took over. Latched: later
    // swapchains and later menu changes to NVIDIA go straight to FidelityFX
    // instead of loading the DLL again. The tray is not told; the flight
    // recorder is (synthesis_initialize, phase I).
    bool nvidia_backend_unavailable{};
    // Fixed for the session. A depth that engaged on load would re-phase the
    // whole pipeline whenever the scene got heavy, costing a repeated frame
    // each time, and where it settled would depend on what the player did.
    // The one change allowed is downward, while arming, before anything has
    // been generated: see fall_back_to_shallow_pipeline.
    bool deep_pipeline{};
    // How many frames the runtime is handed for each application frame: two,
    // one synthetic and the real one, or three with "3X Frame Gen", where a
    // second synthetic fills the extra display period of an application
    // running at a third of the display rate. The application's virtual
    // period, the once-per-frame hold, the synthetic ring and the
    // interpolation instants all follow it. Three ran the shallow pipeline
    // only until DCS VR Control 0007, which gives it a deeper one of its own
    // on a D3D12 binding (triple_deep_supported, xrfg::latency::TripleDepth).
    // Not through the D3D11 interop, whose publish carries one synthetic; the
    // Vulkan interop's carries both.
    //
    // It follows the tray's switch while the session runs
    // (apply_live_frame_multiplier), which is the one thing allowed to move
    // the depth mid-session: the user asked for it, and it is done on an
    // empty presenter queue, so the pipeline re-phases once, on a frame
    // that primes. Atomic because the application's wait may run on another
    // thread than the xrEndFrame that changes it.
    std::atomic<std::uint32_t> frames_per_application_frame{2};
    // The depth the ini asked for, which is what a session goes back to
    // when 3X is switched off.
    bool deep_pipeline_configured{};
    // The synthetic ring has two slots - the session started in the deeper
    // pipeline or in 3X - which both of those need and which is what lets
    // the session move between them without making a swapchain. Cleared
    // with the ring by fall_back_to_shallow_pipeline.
    bool two_slot_synthetic_ring{};
    // DCS Control (0034): the ring's second synthetic slot is made only when
    // first needed (`[ofxr] lazy_synthetic_slot`, on by default): set at
    // creation for adaptive 2X/3X at the shallow depth on a D3D12 binding (the
    // D3D11 bridge's included), whose 2X uses one slot only. The deeper
    // pipeline uses both at 2X already and a session that starts in 3X needs
    // both at once: those make both at arming, as before. Wanted latches at
    // the first need (every generation then gets its slot; one armed later
    // makes both at once); ready_all once every generation has it. Failed: a
    // creation was refused, and 3X stays out of reach for the session.
    bool lazy_second_synthetic{};
    std::atomic<bool> second_synthetic_wanted{false};
    std::atomic<bool> second_synthetic_ready_all{false};
    std::atomic<bool> second_synthetic_failed{false};
    // The xrEndFrame thread: a held switch has been logged (once per wait).
    bool second_synthetic_hold_logged{};
    // The switch can be followed live: a binding 3X covers, and a ring it
    // fits in.
    bool triple_switchable{};
    // The application's xrEndFrame thread only.
    std::chrono::steady_clock::time_point triple_poll_at{};
    // Held while this session cannot follow the switch, so the tray can say
    // a restart is needed.
    xrfg::implicit_layer::FixedFrameMultiplierMarker fixed_frame_multiplier;
    // `[ofxr] vulkan_bridge`: off, a Vulkan session passes through. See
    // implicit_layer::read_vulkan_support for why it is a choice.
    bool vulkan_support{};
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options{};
    bool dlss_motion_vectors{};
    SessionGraphicsBinding graphics_binding{SessionGraphicsBinding::none};
    std::uint64_t graphics_binding_capabilities{};
    // Set once the runtime has refused a private swapchain. A runtime caps how
    // many swapchains one session may hold at all -- SteamVR hands out 16 --
    // and the application is usually still creating its own when the layer
    // reaches that ceiling, so the private swapchains already taken are what
    // makes the application's next creation fail. Hand the whole budget back
    // and pass frames through for the rest of the session: an application that
    // cannot finish creating its swapchains has no way to recover, while one
    // that merely loses generation carries on.
    std::atomic<bool> generation_budget_exhausted{false};
    // DCS Control (0042): generation was turned on in a session that has no
    // D3D12 device for it (started panel only): refused, restart needed.
    std::atomic<bool> generation_restart_needed{false};
    Microsoft::WRL::ComPtr<ID3D11Device> d3d11_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3d11_context;
    // The application's Vulkan session, for the interop; the queue is the
    // application's own, which is why a Vulkan session never takes a
    // presenter (presenter_forbidden).
    xrfg::VulkanSessionBinding vulkan_binding;
    // Serialises this layer's entries into the runtime for as long as the
    // application's binding is D3D11. See RuntimeEntry below for why the gate
    // is here rather than on the device. Recursive because the frame path
    // already nests these calls inside one another on one thread.
    std::recursive_mutex runtime_entry_mutex;
    std::uint64_t runtime_entry_count{};       // runtime_entry_mutex
    std::uint64_t runtime_entry_contended{};   // runtime_entry_mutex
    std::uint64_t runtime_entry_wait_ns{};     // runtime_entry_mutex
    std::uint64_t runtime_entry_wait_max_ns{}; // runtime_entry_mutex
    std::uint64_t runtime_entry_hold_max_ns{}; // runtime_entry_mutex
    Microsoft::WRL::ComPtr<ID3D12Device> d3d12_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> d3d12_queue;
    // Synthesis runs here rather than on the application's queue. The work
    // itself is short - the pack and composite command lists measure 249 us
    // per swapchain against MSFS 2024, and the 1610 us of optical flow runs
    // on the OFA engine rather than on any D3D12 queue - but the queue waits
    // on the OFA fence between them, and submitting that on the application's
    // queue blocks everything the application has already queued behind it,
    // which is its next frame's rendering. On a queue of its own the wait
    // holds only this. Null when the application binds D3D11, where
    // d3d12_queue is already the layer's own bridge queue.
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> d3d12_synthesis_queue;
    // DCS Control (0038): `[ofxr] parallel_eye_synthesis` (0 or 1), set
    // only where there is a d3d12_synthesis_queue: each application
    // swapchain's synthesizer then gets a queue of its own like it
    // (own_synthesis_queue). 0: every synthesizer shares
    // d3d12_synthesis_queue, as before.
    // DCS Control (0057): level 2's optical_flow_chain is gone.
    std::uint32_t parallel_eye_synthesis{};
    // The queue the runtime is handed at session creation, in place of the
    // application's, on a native D3D12 session. Null where that could not be
    // arranged, and then d3d12_queue is what the runtime has.
    //
    // A D3D12 runtime judges a frame complete by the work queued on the
    // binding queue up to the xrEndFrame that names it: it passes that queue
    // to the compositor with each texture, and the compositor waits for the
    // queue to reach the point of submission. Handed the application's queue,
    // that point sat behind whatever the game had queued since it was last
    // released - its whole next frame, in the deeper pipeline - and one half
    // of every pair became visible to the compositor only when that frame
    // had rendered. Measured on Hogwarts Legacy at 8344x3268: the real
    // frame's mark cleared 7.6 ms after its hand-over (p50) and past the
    // compositor's render start on 88% of the frames the compositor never
    // showed, against 4% of the ones it did.
    //
    // With a queue of the layer's own, the only work ahead of a submission
    // is what the layer put there: a wait for the synthesis that wrote a
    // private image, and a wait for the application's release of any image
    // of its own that the frame names. The game's own rendering is never in
    // front of it, and the join before a private image's release no longer
    // holds the game's next frame either.
    //
    // Two joins keep the runtime's ordering intact across the two queues,
    // both GPU-side. At each of the application's releases, its queue
    // signals app_release_fence; before each downstream xrEndFrame the
    // binding queue waits for the value that stood at the application's own
    // xrEndFrame, which every image the frame names was released before.
    // It does not wait at the release itself: that would put the game's
    // next frame back in front of the next hand-over. After each of the
    // application's xrWaitSwapchainImage calls, the binding queue signals
    // reacquire_fence and the application's queue waits for it, so whatever
    // the runtime queued there to keep the image safe to write still holds
    // the application's writes.
    //
    // SteamVR only. Virtual Desktop measured a slight loss with it and has
    // the application's queue back. Pimax's runtime measured no difference
    // either way - MSFS 2024 at 72 Hz, 1.44 two-period waits a second on the
    // application's queue against 1.43 on the layer's - so it keeps the
    // application's queue as well.
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> binding_queue;
    Microsoft::WRL::ComPtr<ID3D12Fence> app_release_fence;
    Microsoft::WRL::ComPtr<ID3D12Fence> reacquire_fence;
    std::mutex binding_join_mutex;
    std::uint64_t app_release_counter{};   // binding_join_mutex
    std::uint64_t reacquire_counter{};     // binding_join_mutex
    // app_release_counter as it stood when the application entered its
    // current xrEndFrame. frame_call_mutex.
    std::uint64_t app_end_frame_release_value{};
    // Some SteamVR configurations throttle the inline second wait/begin/end
    // cycle to the application's half-rate interval. After that behavior is
    // measured, the dedicated presenter becomes the sole owner of downstream
    // calls while the application observes a virtual half-rate loop.
    std::mutex presenter_mutex;
    std::condition_variable presenter_condition;
    // DCS Control (0040): timed, so the application's takes of it can be
    // bounded (lock_presenter_content_bounded).
    std::timed_mutex presenter_content_mutex;
    std::deque<std::shared_ptr<PresenterSubmission>> presenter_submissions;
    std::shared_ptr<GeneratedFrameEndInfo> presenter_last_frame;
    std::thread presenter_thread;
    // When the presenter last handed a frame to the runtime, and the period it
    // was told to expect. The presenter paces itself against these because
    // xrWaitFrame cannot be relied on to do it: see pace_presenter_submission.
    // Guarded by presenter_mutex.
    // When the next submission is due. Advanced by exactly one period per
    // submission rather than measured from the previous one, so the loop's own
    // cost lands as a constant offset instead of accumulating into the
    // cadence. Chaining each wait off the last submission added about 4.6 ms
    // of per-cycle overhead to a 10 ms pace and held the runtime to 64/s.
    std::chrono::steady_clock::time_point presenter_next_submit{};
    // The best phase this presenter has managed lately: predictedDisplayTime
    // minus the moment the frame aimed at it was actually submitted, reduced
    // modulo the display period. The two clocks have different epochs, so the
    // value is meaningless on its own and exact as a comparison - which is
    // all the phase needs.
    std::int64_t presenter_lead_reference{};
    bool presenter_lead_valid{};
    // When the previous submission actually went out, so the phase controller
    // can tell whether a lead was achieved on the grid or by overshooting it.
    std::chrono::steady_clock::time_point presenter_last_submitted_at{};
    // Consecutive submissions that landed one scanout apart. Phase only means
    // anything once the rate is right, so the correction waits for a run of
    // them - see the comment at the controller.
    std::uint32_t presenter_on_grid_streak{};
    // What each half of the pair costs downstream, smoothed. The synthetic's
    // xrEndFrame costs more than the real frame's exactly when the runtime is
    // blocking on pixels that are not finished, so the difference between them
    // is that block. The real frame is the baseline rather than a constant
    // because it absorbs whatever the runtime charges per submission
    // regardless - 0.65 to 0.81 ms across every capture here, and different
    // elsewhere. Diagnostic: nothing schedules on these.
    std::chrono::nanoseconds presenter_synthetic_call_mean{};
    std::chrono::nanoseconds presenter_real_call_mean{};
    // Reported every kCallReportFrames submissions as presenter_transition
    // 301, with the pair gaps below.
    std::uint32_t presenter_call_report_tick{};
    // The interval between the two hand-overs of a pair, measured where it
    // matters - between the calls, so it already carries whatever the runtime
    // spent inside the synthetic's. One display period when the spacing is
    // right. Diagnostic: nothing schedules on this either. An earlier build
    // held a floor under it, on figures that did not survive being checked
    // against what the compositor actually scanned out.
    std::chrono::steady_clock::time_point presenter_synthetic_returned_at{};
    std::chrono::nanoseconds presenter_pair_gap_mean{};
    // The interval on the *other* side of the synthetic: from the real frame's
    // hand-over to the synthetic's. This is the one that decides whether the
    // synthetic gets a scanout at all - measured over 1146 of them, the ones
    // the compositor presented arrived a median 11.032 ms after the previous
    // frame and the ones it dropped 9.568 ms, with the dropped set's p90 at
    // 10.267, below one period almost without exception. 99.9% of the dropped
    // ones followed a real frame that had been presented: two frames inside one
    // scanout, and the second one loses.
    std::chrono::steady_clock::time_point presenter_real_returned_at{};
    std::chrono::nanoseconds presenter_pair_lead_gap_mean{};
    bool presenter_schedule_valid{};
    // The display time the runtime reported for the previous internal
    // xrWaitFrame, and how many slots the pace has been asked to give back.
    //
    // The schedule above is a steady_clock grid. The compositor scans out on
    // the display's clock, and nothing related the two: the phase between
    // them was whatever it happened to be when the presenter thread started,
    // and no path corrected it. A grid sitting just after the compositor's
    // deadline makes every submission miss the scanout it was built for and
    // land in the next, so each scanout sees either nothing new or two
    // frames - continuously, not occasionally, and latched for the life of
    // the session, which is why leaving and re-entering changed everything.
    //
    // predictedDisplayTime is the runtime naming the scanout each frame is
    // for, so consecutive waits advancing by exactly one period is the lock
    // condition, and the delta is the error. Guarded by presenter_mutex.
    XrTime presenter_last_predicted_display{};
    bool presenter_last_predicted_valid{};
    // When the presenter's previous xrEndFrame returned.
    //
    // On a runtime other than SteamVR the steady_clock grid is not held at
    // all: such a runtime paces the presenter with its own xrWaitFrame, and
    // its return is the deadline signal. Holding a grid on top of it put a
    // second clock that knew nothing of the runtime's deadline between that
    // return and xrEndFrame. Measured on Pimax OpenXR, MSFS 2024, 72 Hz: the
    // wait blocked a median 3.7 ms and the grid then held 9.5 ms, the
    // runtime's next wait blocked two periods, the grid counted itself behind
    // and submitted back to back - 8.5% of scanouts missed and 6.4% doubled,
    // where the same title on SteamVR had 0.6% and none. Without the hold,
    // 0.8% and 0.1%.
    //
    // What is kept is a floor of half a period between hand-overs, measured
    // from this timestamp. Virtual Desktop returns the wait instantly while
    // the application is behind, and with nothing spacing them two frames
    // went out 2 ms apart: 12% of submissions at 144 Hz with the game at
    // 55 fps, against 1-2% under the grid, and 83% of them straight after a
    // wait that returned in under half a millisecond. A floor from the
    // previous call cannot drift the way a grid could, and in the paced
    // steady state, where hand-overs are a period apart, it never fires.
    // Presenter thread only.
    std::chrono::steady_clock::time_point presenter_last_end_returned_at{};
    // Where the application's frames complete within the presenter's cycle,
    // and the release delay that keeps that away from the pop.
    //
    // The presenter takes a frame at its pop, once per cycle, and the
    // application is released once per pair from the presenter's serial. On a
    // runtime whose wait paces the presenter, the pop is the wait's return,
    // so the application is released on a cycle boundary, spends its frame
    // time, and its next xrEndFrame lands wherever that time puts it. On
    // Pimax OpenXR, MSFS 2024 at 72 Hz, that was 12.2 ms into a 13.8 ms cycle:
    // 65-72% of the application's frames completed within 1.5 ms of the pop,
    // and its own frame-time jitter decided which cycle took each one - a
    // third of them went out a whole cycle earlier or later than the frame
    // before, a 13.8 ms latency step on every such frame, felt as the head
    // pose jittering. On SteamVR the pace hold moves the pop mid-cycle and
    // 99.1% of the application's frames sit exactly two cycles apart.
    //
    // So the completion phase is measured at xrEndFrame entry against the
    // last pop, modulo the period, and while its median sits within
    // kCompletionPhaseBand of the boundary the release is delayed by whatever
    // moves it a quarter period past the pop - once, then held there. The
    // offset wraps at one period: a whole cycle of delay buys nothing. Costs
    // up to a period of the application's latency, about a third of one on
    // the measured scene, and only while its completion sits on the boundary.
    // Not on SteamVR, whose completion already sits mid-cycle - held on a
    // fast application too: Cyberpunk 2077 finishing in 13 ms and held 8-10
    // ms per pair completed 2.3 ms after the real submission, sd 0.4, in
    // every window of a session that delivered 77 frames a second, and V375
    // running the steering there stepped 0.7 ms and changed nothing. Guarded
    // by presenter_mutex.
    std::chrono::steady_clock::time_point presenter_pop_at{};
    std::array<std::chrono::nanoseconds, 8> application_completion_phase{};
    std::uint32_t application_completion_samples{};
    std::chrono::nanoseconds application_release_offset{0};
    // 3X only: how long the application is kept, after its frame is handed
    // over, before it is released to render the next one.
    //
    // Released at the previous real frame's hand-over, an application that
    // needs a third of its 3-period cycle finishes two periods before its
    // frames can start to be shown: the previous frame's two synthetics and
    // its real frame are still in front. Measured at 90 Hz on The Callisto
    // Protocol and MSFS 2024, the application entered xrEndFrame 10-13 ms
    // after its release and its real frame went out 53-57 ms after that,
    // against 31 ms for a pair in the deeper pipeline. Everything it waited
    // was latency: its poses and its input were that much older when shown.
    //
    // The delay is found, not computed, because what bounds it is when the
    // GPU finishes the frame and its synthesis, which the layer cannot see
    // from the application's call. What it can see is whether the next
    // frame's first synthetic is queued and written a set margin before it
    // is handed over.
    //
    // On SteamVR the margin is kTripleReadinessMargin, and the presenter
    // looks that long before the hand-over, inside the pace's own hold
    // (pace_presenter_submission). Synthesis is a few milliseconds of GPU
    // time; asking for it a whole display period early - at the previous
    // real frame's hand-over, which was the first version of this test -
    // left most of that period unused: The Callisto Protocol settled at 4 ms
    // of delay with the application still finishing 8 ms before it could be
    // queued.
    //
    // A runtime that paces the presenter with its own wait gives no such
    // hold to look from. There the test was first made at the previous real
    // frame's hand-over, a whole period early, and on Pimax OpenXR with DCS
    // World at 90 Hz that failed on every frame of a flight - "delay 0,
    // ceiling 0, 30 of 30 late" each second - while the same first synthetics
    // were written by their own hand-over on all but a handful. So off
    // SteamVR the first synthetic is judged at its own hand-over: late when
    // it goes to the runtime unwritten, or when its slot comes with nothing
    // queued and the previous frame is repeated. The runtime still has until
    // its compositor runs to see the pixels (it waits on the binding queue),
    // which is the margin that test kept. (DCS VR Control.) That was the
    // test until 0004, below; SteamVR keeps the yes/no test above.
    //
    // DCS VR Control (0004): off SteamVR that yes/no test is replaced by how
    // much earlier or later than its hand-over the first synthetic was
    // written (LeadReadiness, xrfg::latency::observe_triple_slack). The first
    // live DCS flight with the yes/no test logged "delay 0, 30 of 30 late, 30
    // handed over unwritten, ceiling 22.2 ms" every second: its frames were
    // queued ~1.5 ms before their first synthetic's slot and that synthetic
    // was written ~30 ms after it, so no delay was ever possible - but the
    // test could not say so, nor tell it from a title with plenty of room
    // and two slow frames a second, which it never raised for either. The
    // slack test raises by the room it measures and backs off by the
    // shortfall it measures; 802 records each window's slack.
    //
    // It is judged over thirty frames, a second of them, because a frame
    // that runs long is late whatever the delay, and stepping back for each
    // one held the delay far below what the title could take. See
    // xrfg::latency::TripleReleaseTuner for the steps, the ceiling and the
    // hold that backs off after each failed probe. Guarded by
    // presenter_mutex.
    xrfg::latency::TripleReleaseTuner triple_release;
    // A real frame has gone out and the next hand-over is a frame's first
    // synthetic: the pace looks at it before that hand-over.
    bool triple_release_probe_due{};
    // Off SteamVR: a real frame has gone out in 3X, so the next slot is due
    // a first synthetic and is judged.
    bool triple_leader_due{};
    // DCS Control (0078): the first synthetic on a runtime whose xrEndFrame
    // waits for its output (xrfg::latency::HandOverBlock, LeaderLead; GitHub
    // #23). `leader_lead_enabled`: `[ofxr] leader_lead`, off SteamVR, read
    // at the session's creation; it acts at the shallow depth in 2X's shape
    // only (adaptive cadence's 2 and 3 included). The detector, the lead
    // and the hand-overs waiting for their output's time are guarded by
    // presenter_mutex; `leader_lead_armed` mirrors the detector's latch for
    // the application's thread, which then gives each frame's first
    // synthetic a LeadReadiness for the readiness probe to stamp. The three
    // `leader_block_*` are the presenter thread's own: the hand-over it just
    // made, judged when the runtime's next wait returns.
    bool leader_lead_enabled{};
    xrfg::latency::HandOverBlock hand_over_block;
    xrfg::latency::LeaderLead leader_lead;
    std::atomic<bool> leader_lead_armed{false};
    // DCS Control (0079): adaptive cadence answering for its missed slots
    // (GitHub #23). `cadence_accountable_enabled`: `[ofxr]
    // cadence_accountable`, off SteamVR, read at the session's creation; it
    // acts under adaptive cadence at the shallow depth only.
    // `leader_late_streak`: first synthetics handed over late in a row
    // (the presenter thread writes; the application's hold reads and
    // clears). `release_rephase`: when that hold may wait a presenter frame
    // less (xrfg::latency::ReleaseRephase); guarded by presenter_mutex.
    // `release_rephase_anchor`: a hold was released a presenter frame
    // short, so each release is a period further from where its frame
    // lands and the told time's estimate is counted from a period later;
    // until the count starts over. Guarded by presenter_mutex.
    // `test_leader_unwritten`: tests only (XRFG_TEST_LEADER_UNWRITTEN set
    // when the session is created): every first synthetic counts as handed
    // over unwritten for 0078's detector, so a fake runtime that keeps
    // xrEndFrame past the slot arms it without a GPU slow enough to leave
    // the output unwritten (the call chain's dcs-cadence-held).
    bool test_leader_unwritten{};
    bool cadence_accountable_enabled{};
    std::atomic<std::uint32_t> leader_late_streak{0};
    xrfg::latency::ReleaseRephase release_rephase;
    bool release_rephase_anchor{};
    struct LeaderHandOver {
        std::shared_ptr<LeadReadiness> lead;
        xrfg::latency::Nanoseconds handed_ns{};
    };
    std::deque<LeaderHandOver> leader_hand_overs;
    bool leader_block_pending{};
    bool leader_block_written{};
    xrfg::latency::Nanoseconds leader_block_call{};
    // DCS VR Control: the display time the application is told under the
    // presenter, moved to name the scanout its real frame lands on; see
    // xrfg::latency::DisplayTimeCorrector. Fed by the presenter with every
    // real frame it hands over. Guarded by presenter_mutex.
    bool display_time_correction_enabled{};
    xrfg::latency::DisplayTimeCorrector display_time_corrector;
    // DCS VR Control: adaptive 2X/3X ("[ofxr] adaptive_frame_gen"). The
    // controller, its work samples and its missed slots are guarded by
    // adaptive_mutex; the samples come from the readiness probe's thread and
    // the decisions are taken on the application's xrEndFrame thread, in
    // apply_live_frame_multiplier.
    std::atomic<bool> adaptive_active{false};
    std::mutex adaptive_mutex;
    xrfg::latency::AdaptiveFrameGenController adaptive_controller;
    // Missed slots counted by the presenter since the xrEndFrame thread last
    // took them.
    std::atomic<std::uint32_t> adaptive_missed_slots{0};
    // The ini's triple_frame_gen as last read, so a change of it is seen.
    bool adaptive_ini_triple{};
    // When the once-per-pair hold last released the application; the start
    // of its work. The application's xrEndFrame thread only.
    std::chrono::steady_clock::time_point application_released_at{};
    std::chrono::steady_clock::time_point latency_status_at{};
    // DCS VR Control (0004): throughput evidence (the xrEndFrame thread), and
    // the layer's own GPU time - synthesis, where it is harvested, and the
    // D3D11 bridge's copies - added up until that thread takes it.
    ApplicationThroughput throughput;
    std::atomic<std::int64_t> layer_gpu_ns{0};
    // DCS VR Control (0006): the time the layer's queue waited for the NVIDIA
    // optical-flow engine, kept out of layer_gpu_ns and logged on its own.
    std::atomic<std::int64_t> layer_optical_flow_ns{0};
    // DCS VR Control (0004): the 3X release delay's slack samples off
    // SteamVR (LeadReadiness), and the tuner epoch they are tagged with,
    // advanced whenever the tuner is reset.
    TripleSlackSink triple_slack_sink;
    std::atomic<std::uint32_t> triple_release_epoch{0};
    // DCS VR Control (0006): late submissions and the 3X late-frame skip.
    //
    // Each submission is timed from the return of the runtime's xrWaitFrame
    // for its slot to its call into the runtime's xrEndFrame, less the pace's
    // own deliberate hold (see xrfg::latency::kLateSubmissionThreshold), and
    // tallied by kind for submission_timing. Presenter thread only.
    xrfg::latency::SubmissionTally submission_tally;
    std::chrono::steady_clock::time_point submission_tally_at{};
    std::uint32_t skip_slots_second{};
    std::uint32_t skip_unavailable_second{};
    std::uint32_t skip_ready_second{};
    // `[ofxr] late_frame_skip`. Fixed for the session.
    bool late_frame_skip_enabled{false};
    // DCS VR Control (0010): `[ofxr] smooth_cursor` and the cursor images,
    // read once per session (on the first synthesizer that wants them).
    bool smooth_cursor{false};
    std::filesystem::path cursor_templates_directory;
    std::mutex cursor_templates_mutex;
    std::optional<xrfg::CursorTemplateSet> cursor_templates;
    // DCS VR Control (0007): 3X can take the deeper pipeline on this binding
    // (D3D12, the D3D11 bridge's included): deep_pipeline=1 then applies to
    // 3X as well. Fixed for the session.
    bool triple_deep_supported{};
    // The 3X deeper pipeline's one re-presented slot (see
    // xrfg::latency::TripleDepth). Guarded by presenter_mutex.
    xrfg::latency::TripleDepth triple_depth;
    // DCS Control (0029): the bound on the application's waits for the
    // presenter and the latch that fails generation open when one runs out
    // (xrfg::latency::GenerationStall). Guarded by presenter_mutex;
    // generation_stalled mirrors the latch for the xrEndFrame thread, and
    // generation_stall_serial counts trips so that thread clears the
    // generation continuity once per trip (generation_stall_cleared, its own).
    xrfg::latency::GenerationStall generation_stall;
    std::atomic<bool> generation_stalled{false};
    std::atomic<std::uint32_t> generation_stall_serial{0};
    std::uint32_t generation_stall_cleared{};
    // `[ofxr] diag_vram`. Fixed for the session.
    bool diag_vram{};
    // DCS Control (0031): `[ofxr] cockpit_mask`, fixed for the session, and
    // its consumer, made on first use on the synthesis device (once; null if
    // that failed). Under cockpit_mask_mutex.
    bool cockpit_mask_enabled{};
    std::mutex cockpit_mask_mutex;
    std::shared_ptr<xrfg::CockpitMaskConsumer> cockpit_mask;
    bool cockpit_mask_tried{};
    // DCS Control (0042): since when (steady ns, 0 none) the first frame to
    // pair a mask is awaited after a latch re-arm (951) or a mask stall's
    // recovery (cockpit_mask result=15), and which; logged once as
    // cockpit_mask result=16.
    std::atomic<std::int64_t> mask_pairing_since_ns{0};
    std::atomic<std::uint32_t> mask_pairing_cause{0};
    // DCS VR Control (0011): when vram_status was last logged.
    std::uint64_t vram_logged_ms{};
    // When the application's thread last entered xrBeginFrame, for the
    // blocked-interval attribution (sample_application_throughput).
    std::atomic<std::int64_t> application_begin_entered_ns{0};
    // Application frames ended, read by the GPU statistics sampler.
    std::atomic<std::uint64_t> application_frames_ended{0};
    bool gpu_stats_tried{}; // the xrEndFrame thread
    // The skip itself (see xrfg::latency::LateFrameSkipController): while it
    // is on, the application's xrEndFrame makes one synthetic per frame, at
    // the second synthetic's instant, and the presenter re-presents the
    // previous real frame in the slot the first synthetic would have taken.
    // The controller and the fields below are guarded by presenter_mutex;
    // late_skip_active is what the xrEndFrame thread reads.
    xrfg::latency::LateFrameSkipController late_skip;
    std::atomic<bool> late_skip_active{false};
    // DCS VR Control (0009): the synthesis fences of a first synthetic handed
    // over before it was written, judged at the next slot (a missed slot
    // only if still unwritten then). presenter_mutex.
    std::vector<std::pair<Microsoft::WRL::ComPtr<ID3D12Fence>, std::uint64_t>>
        unwritten_leader_ready;
    // DCS VR Control (0009): scene changes (xrfg::latency::SceneChange). The
    // xrEndFrame thread's last entry, and the gap it saw, handled at the
    // next apply_scene_change.
    std::chrono::steady_clock::time_point scene_last_end_entry{};
    std::int64_t scene_change_gap_ns{-1};
    // DCS Control (0045): the presenter's part of the last scene change,
    // pending until the content lock is had (xrfg::latency::SceneReset), and
    // whether adaptive control was probing when that change started it over.
    // The xrEndFrame thread's own, as scene_change_gap_ns is.
    xrfg::latency::SceneReset scene_reset;
    bool scene_reset_was_probing{};
    std::uint32_t scene_changes{};
    // The last submission was a fresh real frame, so this slot is the one a
    // first synthetic takes in 3X.
    bool presenter_previous_real{};
    // The last submission was a slot the skip re-presented: a first synthetic
    // that turns up now (a frame prepared just before the skip engaged) has
    // had its slot, and is dropped rather than shown a slot late.
    bool presenter_skip_slot_consumed{};
    // The real frame the skip re-presents: the last fresh submission when
    // that was a real frame made entirely of the layer's own projection
    // layers (no application swapchain, no other layer kinds), and null
    // otherwise. Reset wherever presenter_last_frame is, for the same
    // reasons.
    std::shared_ptr<GeneratedFrameEndInfo> presenter_skip_repeat;
    // DCS Control (0050): `[ofxr] pipelined_deep_hold` (see
    // hold_repeat_locked) and `[ofxr] async_arm` (see ensure_frame_generation),
    // fixed for the session.
    bool pipelined_deep_hold{};
    bool async_arm{};
    // DCS Control (0050): the application frames whose capture into the
    // private current images has begun, counted from 1 (the frame's own
    // number is GeneratedFrameEndInfo::capture_epoch), and the number of the
    // frame a hold is re-presenting from the late-frame skip's copy while the
    // presenter has it in the runtime's xrEndFrame (0 none): a capture that
    // would take that frame's private slot again waits for it to go out
    // (begin_capture_epoch). Under presenter_mutex.
    std::uint64_t capture_epoch{};
    std::uint64_t hold_repeat_in_flight{};
    // First synthetics handed over late in 3X, for adaptive control's status
    // (AdaptiveStats::late_leaders); taken by the xrEndFrame thread.
    std::atomic<std::uint32_t> adaptive_late_leaders{0};
    // DCS Control (0032): adaptive cadence (`[ofxr] adaptive_cadence`, read
    // once per session; see xrfg::latency::CadenceController). It runs while
    // adaptive control does (cadence_running, written by the xrEndFrame
    // thread): the session keeps 2X's shape, the controller (under
    // adaptive_mutex) decides after each application frame the cadence the
    // next one gets (cadence_hold: 1, 2 or 3), and the next xrWaitFrame
    // takes it as that frame's own (PendingApplicationFrame::frames): its
    // synthetics plus one, the periods it is handed and told, and the
    // presenter frames the once-per-frame hold keeps it.
    bool cadence_configured{};
    // DCS Control (0070): `[ofxr] cadence_preference` (0 steady, 1 balanced,
    // 2 rate), logged as c of adaptive_switch result=13 when cadence starts.
    std::uint32_t cadence_preference{};
    // DCS Control (0057): 0037's content_time_fraction and 0039's
    // slot_content_time (and their latency windows, backoff and record) are
    // gone with their keys: synthetics are placed by the display times.
    std::atomic<bool> cadence_running{false};
    std::atomic<std::uint32_t> cadence_hold{2};
    xrfg::latency::CadenceController cadence_controller;
    // The hold of the application's last release, which its display time
    // counts from while that hold lasts (presenter_mutex). Outside adaptive
    // cadence, frames_per_application_frame.
    std::uint32_t application_release_frames{2};
    // The display time the last frame was told, without the correction
    // (presenter_mutex; 0: none, the next is anchored on the presenter's
    // estimate), and the slots gained since - one per slot the presenter
    // lost (the runtime skipped it, or the previous frame went out again),
    // less what a frame queued short of its cadence - which the next frame's
    // told time carries (see xrfg::latency::cadence_told_time).
    XrTime cadence_told_base{};
    std::atomic<std::int64_t> cadence_slip{0};
    // DCS Control (0059): the told time's offset per level, resynchronised
    // on where real frames are shown (presenter_mutex; see
    // xrfg::latency::CadenceTimeResync). Starts over with the told time.
    xrfg::latency::CadenceTimeResync cadence_resync;
    // DCS Control (0060): whether the application has gone idle, for the 1X
    // deadline (xrfg::latency::cadence_application_idle): its xrEndFrame
    // calls in progress, when one last entered or returned (steady_clock,
    // ns; 0 none), and the runtime's STOPPING, LOSS_PENDING or EXITING seen
    // for this session (until its next READY). Atomics: written by the
    // application's threads and xrPollEvent, read by the presenter. And,
    // under presenter_mutex, whether the deadline's stand-down was recorded
    // (presenter_transition 408) since it last armed.
    std::atomic<std::uint32_t> application_end_frames_inside{0};
    std::atomic<std::int64_t> application_end_activity_ns{0};
    std::atomic<bool> application_session_ending{false};
    bool cadence_one_idle_logged{};
    // DCS Control (0061): the cadence level the presenter saw last, so the
    // 408 record re-arms on every entry to 1X (presenter_mutex).
    std::uint32_t cadence_one_idle_level{};
    // The submissions the last application frame queued, for the admission
    // bound (xrfg::latency::cadence_admission_bound). xrEndFrame thread.
    std::uint32_t cadence_previous_frames{};
    // Once a second, adaptive_throughput result=6: frames ended by their
    // cadence (index 0: told more periods than that, 1-3: 1X, 2, 3) and
    // changes of the controller's cadence (the xrEndFrame thread), and
    // slots missed at 1X (the presenter's, from the runtime's predicted
    // display times).
    std::array<std::uint32_t, 4> cadence_frames_second{};
    std::uint32_t cadence_changes_second{};
    std::atomic<std::uint32_t> cadence_missed_second{0};
    // DCS Control (0067): the cadence most frames of the last second ended
    // with (1-3; 0 none yet), for the in-headset panel: under adaptive
    // cadence frames_per_application_frame stays the 2X shape, so the panel
    // showed "2x" while frames went out at 3X.
    std::atomic<std::uint32_t> cadence_shown{0};
    std::chrono::steady_clock::time_point cadence_status_at{};
    // DCS Control (0032): synthesis's own GPU time, which layer_gpu_ns adds
    // to the D3D11 bridge's copies: what 1X frees. Taken by the xrEndFrame
    // thread.
    std::atomic<std::int64_t> layer_synthesis_gpu_ns{0};
    // Declared after everything its thread reports into, so it is destroyed
    // (and its thread joined) before them.
    std::unique_ptr<ReadinessProbe> readiness_probe;
    // DCS VR Control (0007): the same for the GPU statistics sampler, whose
    // thread reads application_frames_ended.
    std::unique_ptr<xrfg::GpuStatsSampler> gpu_stats;
    // The application's thread only.
    HANDLE application_release_timer{};
    // A condition variable waits on the system tick, which is 15.6 ms by
    // default on Windows. Every pace wait rounded up to that, so an 11.11 ms
    // schedule produced 15.5 ms submissions and exactly 64/s no matter what
    // the schedule asked for. A high-resolution timer sleeps to well under a
    // millisecond without changing the process-wide timer period, which a
    // layer has no business doing to its host.
    HANDLE presenter_pace_timer{};
    // DCS Control (0059): the 1X deadline's wait (cadence_one_deadline_armed_
    // locked), on the presenter thread: a high-resolution timer for the
    // deadline and an auto-reset event every queued submission sets, waited
    // for together - a condition variable's timeout is the 15.6 ms system
    // tick, three times the 5.6 ms deadline at 90 Hz. Made the first time a
    // deadline is armed, under presenter_mutex (the event is set under it).
    HANDLE presenter_one_timer{};
    HANDLE presenter_frame_event{};
    // The smallest display period the runtime has reported, which is the one
    // the hardware actually scans at. Not the latest reported value: SteamVR
    // returns a multiple of the true period when it considers the caller
    // behind - 11.1, then 55.6, then 22.2 ms within a few frames - so pacing
    // against the latest value lets a slow frame widen the pace, which makes
    // the next frame later still. That spiral throttled the presenter to
    // 3.7 Hz and froze the session.
    XrDuration presenter_display_period{};
    // DCS Control (0063): a longer period that persists (the headset's
    // refresh rate lowered mid-session) replaces it; presenter_mutex.
    xrfg::latency::DisplayPeriodRise presenter_period_rise;
    XrFrameState presenter_frame_state{XR_TYPE_FRAME_STATE};
    XrTime last_virtual_display_time{};
    XrResult presenter_failure{XR_SUCCESS};
    std::uint64_t next_presenter_sequence{1};
    std::size_t outstanding_presenter_submissions{};
    bool presenter_frame_state_valid{};
    // The frame the presenter's first cycle adopts instead of waiting: an
    // application wait the runtime still holds un-begun when the presenter
    // starts (DCS World issues its next wait from another thread before the
    // render thread ends the frame). The runtime would block the presenter's
    // own wait until that frame is begun, and the application's begin, which
    // would have done it, has just become virtual. So the presenter begins
    // it. Set at start, consumed by the first cycle.
    XrFrameState presenter_adopted_frame_state{XR_TYPE_FRAME_STATE};
    bool presenter_adopted_frame_state_valid{};
    // The presenter's frame counter, and the count the application was last
    // released at. The application is handed a doubled period, so it has to be
    // released once per pair, and the validity flag above cannot do that: it is
    // a latch set on the presenter's first wait and cleared only on start and
    // stop, so waiting on it returned in microseconds on every frame after the
    // first. An application slow enough to be the limit never noticed, because
    // its own rendering paced it. One fast enough to keep up ran at a frame per
    // display period against a layer that can consume one per pair, and the
    // surplus frame lost the history ring's capture slot and was rendered and
    // thrown away -- one application frame in six on UEVR, at a steady beat,
    // never two in a row.
    std::uint64_t presenter_frame_serial{};
    std::uint64_t application_served_serial{};
    // DCS VR Control: the presenter frame the application was last released
    // at, by the once-per-pair hold, and that frame's predicted display time.
    // With the display time correction on, the application's next display
    // time counts from this frame rather than from whichever the presenter
    // happens to be on when the wait comes in: the slot its real frame lands
    // on is set by the queue at its release, and a release delay or a wait
    // issued a little later would otherwise move what it is told by a whole
    // period, now and then, while the frame lands where it always does.
    XrTime application_release_display_time{};
    std::uint64_t application_release_serial{};
    bool presenter_stop_requested{};
    bool presenter_active{};
    XrSession handle{XR_NULL_HANDLE};
    // Created by the presenter on first use; see JoinProbe. Presenter thread
    // only, apart from its own waiter.
    std::unique_ptr<JoinProbe> join_probe;
    std::uint64_t join_probe_next{};
    // Both the application's thread (at a release) and the presenter (at a
    // submission) signal the probe, and the values must reach the queue in
    // the order they are numbered.
    std::mutex join_probe_mutex;
};

// The queue the runtime orders swapchain images against: the layer's own
// binding queue where one was arranged, otherwise whatever the runtime was
// given (the application's queue, or the D3D11 session's bridge queue).
[[nodiscard]] ID3D12CommandQueue* runtime_queue(const SessionState& state) noexcept {
    return state.binding_queue ? state.binding_queue.Get()
                               : state.d3d12_queue.Get();
}

// The application has released one of its images: mark where its queue
// stands, for the join before a downstream xrEndFrame that names it. See
// SessionState::binding_queue. Nothing waits here.
void mark_application_release(SessionState* state) noexcept {
    if (state == nullptr || !state->binding_queue || !state->app_release_fence ||
        !state->d3d12_queue) {
        return;
    }
    try {
        std::scoped_lock lock(state->binding_join_mutex);
        const std::uint64_t value = state->app_release_counter + 1;
        if (SUCCEEDED(state->d3d12_queue->Signal(
                state->app_release_fence.Get(), value))) {
            state->app_release_counter = value;
        }
    } catch (...) {
    }
}

// The runtime has made one of the application's images safe to write, on the
// binding queue. Carry that to the queue the application will write it on.
void carry_reacquire_to_application(SessionState* state) noexcept {
    if (state == nullptr || !state->binding_queue || !state->reacquire_fence ||
        !state->d3d12_queue) {
        return;
    }
    try {
        std::scoped_lock lock(state->binding_join_mutex);
        const std::uint64_t value = state->reacquire_counter + 1;
        if (SUCCEEDED(state->binding_queue->Signal(
                state->reacquire_fence.Get(), value))) {
            state->reacquire_counter = value;
            static_cast<void>(state->d3d12_queue->Wait(
                state->reacquire_fence.Get(), value));
        }
    } catch (...) {
    }
}

// Before a downstream xrEndFrame: the binding queue waits until the
// application's queue has run past the release of every image of the
// application's that the frame names. `value` is app_release_counter as it
// stood at the application's own xrEndFrame for that frame. A repeat waits
// the same value again, which costs nothing.
void join_runtime_queue_to_application(
    SessionState* state,
    std::uint64_t value) noexcept {
    if (state == nullptr || !state->binding_queue || !state->app_release_fence ||
        value == 0) {
        return;
    }
    static_cast<void>(
        state->binding_queue->Wait(state->app_release_fence.Get(), value));
}

// Lets the binding queue finish what it holds before the session it serves
// goes away. Bounded: a wait it holds for the application's queue could
// otherwise keep this here for as long as the application's queue is stuck.
void drain_binding_queue(SessionState* state) noexcept {
    if (state == nullptr || !state->binding_queue || !state->reacquire_fence) {
        return;
    }
    try {
        std::uint64_t value = 0;
        {
            std::scoped_lock lock(state->binding_join_mutex);
            value = state->reacquire_counter + 1;
            if (FAILED(state->binding_queue->Signal(
                    state->reacquire_fence.Get(), value))) {
                return;
            }
            state->reacquire_counter = value;
        }
        if (state->reacquire_fence->GetCompletedValue() >= value) {
            return;
        }
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event == nullptr) {
            return;
        }
        if (SUCCEEDED(state->reacquire_fence->SetEventOnCompletion(value, event))) {
            WaitForSingleObject(event, 2000);
        }
        CloseHandle(event);
    } catch (...) {
    }
}

// Marks a point in the application's queue, so the probe's waiter can stamp
// when the queue gets there: `record` with the caller's b and c, then 914
// when it completes. 913 is a release's join; 916 is the moment just before
// the presenter's xrEndFrame, which is where a D3D12 runtime takes the queue
// it judges the frame's completion by. Logging on only. See JoinProbe.
void signal_join_probe(
    SessionState* state,
    std::int64_t record,
    std::uint64_t b,
    std::uint64_t c) noexcept {
    if (state == nullptr || runtime_queue(*state) == nullptr ||
        !xrfg::bridge_flight_logger().enabled()) {
        return;
    }
    try {
        std::scoped_lock signal_lock(state->join_probe_mutex);
        if (!state->join_probe && state->d3d12_device) {
            auto probe = std::make_unique<JoinProbe>();
            probe->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (probe->event != nullptr &&
                SUCCEEDED(state->d3d12_device->CreateFence(
                    0,
                    D3D12_FENCE_FLAG_NONE,
                    IID_PPV_ARGS(probe->fence.ReleaseAndGetAddressOf())))) {
                probe->thread =
                    std::thread([raw = probe.get()] { raw->run(); });
                state->join_probe = std::move(probe);
            }
        }
        if (state->join_probe &&
            SUCCEEDED(runtime_queue(*state)->Signal(
                state->join_probe->fence.Get(),
                state->join_probe_next + 1))) {
            const std::uint64_t value = ++state->join_probe_next;
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_vsync_lock,
                record,
                value,
                b,
                c);
            {
                std::scoped_lock lock(state->join_probe->mutex);
                state->join_probe->signaled = value;
            }
            state->join_probe->condition.notify_all();
        }
    } catch (...) {
    }
}

// Sessions that never take a presenter thread, so that every runtime call
// stays on the thread the application makes its own calls on: a D3D11 device
// created single-threaded has no locking for a second thread to rely on
// (single_threaded_d3d11). Such a session runs generation inline and passes
// pipelined frames through.
//
// A Vulkan session is not excluded, although by the API's rules it could
// be: the runtime submits on the queue the application handed it, and a
// Vulkan queue may be driven by one thread at a time, so the presenter's
// frame calls race the application's render thread on that queue. It is
// allowed anyway because the inline path cannot survive SteamVR's throttle:
// No Man's Sky through OpenComposite at 72 Hz, throttled to half rate, had
// SteamVR stop advancing the predicted time after the first inline pair and
// return every wait at once, until the compositor showed one frame pinned
// in space. The presenter is what handles that shape on every other API.
//
// The second D3D11 case is a driver workaround, not a rule of the API: a
// D3D11 session whose frame loop is split across two threads
// (split_frame_loop) - xrWaitFrame from one, xrBeginFrame/xrEndFrame from
// another. DCS World. With a presenter, the NVIDIA D3D11 user-mode driver
// (nvwgf2umx, seen on 616.92 and 617.14, September 2026) faults on its own
// worker thread in SetDependencyInfo: at mission start on this rig, four
// runs out of four, and mid-flight for a reporter on a 4060 Ti, on SteamVR
// and on VDXR alike. The runtime-entry gate (RuntimeEntry) was held when it
// faulted, and so was the context's own ID3D11Multithread section in an
// interim build that held it across the runtime's begin and end - measured
// holding, in a debugger, at the fault - so serialising the calls, against
// the layer and against the game, does not reach whatever the driver keeps
// per thread. That section was removed again. Inline, the same sessions
// ran. The cost is on
// SteamVR only, where the inline second cycle can be throttled to half
// rate, and for this shape only: every other D3D11 title keeps its
// presenter.
//
// To retire it: on a driver newer than 617.14, drop the split_frame_loop
// clause below, run DCS World through several mission starts on SteamVR and
// on VDXR with the flight recorder on, and read DCS's own
// Saved Games\DCS\Logs\dcs.log for a "C0000005 ACCESS_VIOLATION ...
// nvwgf2umx ... SetDependencyInfo" block. One clean start proves nothing;
// one mission ran 27 s before faulting. The dcs-d3d11 call-chain mode
// asserts the refusal and retires with it.
[[nodiscard]] bool presenter_forbidden(const SessionState& state) noexcept {
    return state.single_threaded_d3d11 ||
        (state.graphics_binding == SessionGraphicsBinding::d3d11 &&
         state.split_frame_loop);
}

// Inside xrEndFrame, and inside each swapchain image call, the runtime drives
// the application's single D3D11 immediate context. ID3D11Multithread makes
// each of the runtime's own D3D11 calls atomic and no more, so the sequence
// one of those OpenXR calls issues interleaves with the sequence another
// issues on the other thread, and the driver's dependency tracking walks a
// chain that has moved. That is what kills nvwgf2umx when a presenter thread
// runs beside the application thread on a D3D11 session. Necessary, and not
// sufficient for every title: DCS World faulted the driver with the gate
// held, so its shape never takes the presenter (presenter_forbidden).
//
// Holding the layer's own device section could not cover it and recorded no
// contention at all: that guards the layer's D3D11 work, while the work that
// collides is the runtime's, inside the runtime's own calls. The gate has to
// wrap our entry into the runtime, because that is the only place from which
// the runtime's sequence is reachable.
//
// One OpenXR call's worth of D3D11 work is the unit that has to be atomic, so
// this wraps single calls and never a longer span. xrWaitFrame stays outside
// it deliberately: it blocks for most of a display period and issues no D3D11
// work, and holding it here would hand the application thread exactly the
// stall the presenter exists to remove.
thread_local int runtime_entry_depth = 0;

struct RuntimeEntry {
    explicit RuntimeEntry(SessionState* session) noexcept
        : session_(session != nullptr &&
                           (session->d3d11_device != nullptr ||
                            session->graphics_binding ==
                                SessionGraphicsBinding::vulkan)
                       ? session
                       : nullptr) {
        if (session_ == nullptr) {
            return;
        }
        outermost_ = runtime_entry_depth == 0;
        const auto before = std::chrono::steady_clock::now();
        session_->runtime_entry_mutex.lock();
        entered_ = std::chrono::steady_clock::now();
        ++runtime_entry_depth;
        if (!outermost_) {
            return;
        }
        const auto waited = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                entered_ - before)
                .count());
        ++session_->runtime_entry_count;
        session_->runtime_entry_wait_ns += waited;
        if (waited > session_->runtime_entry_wait_max_ns) {
            session_->runtime_entry_wait_max_ns = waited;
        }
        // A lock handed over uncontended still costs a few hundred
        // nanoseconds, so only a wait long enough to be a real hand-off
        // counts as one thread having found the other inside the runtime.
        if (waited >= 20'000) {
            ++session_->runtime_entry_contended;
        }
    }

    ~RuntimeEntry() {
        if (session_ == nullptr) {
            return;
        }
        --runtime_entry_depth;
        if (outermost_) {
            const auto held = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - entered_)
                    .count());
            if (held > session_->runtime_entry_hold_max_ns) {
                session_->runtime_entry_hold_max_ns = held;
            }
            // Reported in windows rather than per entry: one record per frame
            // would bury the log, and the question this answers - whether the
            // two threads ever meet here - is a rate, not an event.
            // Eight application frames' worth, so a short capture still
            // reports and a long one costs a handful of records a second.
            if (session_->runtime_entry_count >= 64) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::runtime_entry_section,
                    static_cast<std::int64_t>(session_->runtime_entry_contended),
                    session_->runtime_entry_wait_ns /
                        session_->runtime_entry_count,
                    session_->runtime_entry_wait_max_ns,
                    session_->runtime_entry_hold_max_ns);
                session_->runtime_entry_count = 0;
                session_->runtime_entry_contended = 0;
                session_->runtime_entry_wait_ns = 0;
                session_->runtime_entry_wait_max_ns = 0;
                session_->runtime_entry_hold_max_ns = 0;
            }
        }
        session_->runtime_entry_mutex.unlock();
    }

    RuntimeEntry(const RuntimeEntry&) = delete;
    RuntimeEntry& operator=(const RuntimeEntry&) = delete;

private:
    SessionState* session_{};
    bool outermost_{};
    std::chrono::steady_clock::time_point entered_{};
};

// The gate covers exactly one call into the runtime, so a call is what it
// takes. Several frame submissions reach the runtime through the overlay
// rather than through the dispatch pointer, and those are the ones a live
// session actually uses, so the whole submitting expression is handed over
// rather than the dispatch call inside it.
template <typename Call>
[[nodiscard]] auto with_runtime_entry(SessionState* session, Call&& call)
    -> decltype(call()) {
    const RuntimeEntry gate(session);
    return call();
}

// DCS Control (0042): with_runtime_entry for a caller that must never wait
// for the gate (the overlay, under a lock of its own the presenter takes
// while it holds the gate): false, and `call` not run, while another thread
// is inside the runtime.
template <typename Call>
[[nodiscard]] bool try_with_runtime_entry(SessionState* session, Call&& call) {
    const bool gated = session != nullptr &&
        (session->d3d11_device != nullptr ||
         session->graphics_binding == SessionGraphicsBinding::vulkan);
    if (!gated) {
        call();
        return true;
    }
    if (!session->runtime_entry_mutex.try_lock()) {
        return false;
    }
    const std::lock_guard<std::recursive_mutex> held(
        session->runtime_entry_mutex, std::adopt_lock);
    const RuntimeEntry gate(session); // recursive: at once, and counted
    call();
    return true;
}

// The frame paths hold the session by shared_ptr and the swapchain paths by
// raw pointer; the gate does not care which.
template <typename Call>
[[nodiscard]] auto with_runtime_entry(
    const std::shared_ptr<SessionState>& session, Call&& call)
    -> decltype(call()) {
    return with_runtime_entry(session.get(), std::forward<Call>(call));
}

// xrWaitFrame, which the gate covers on D3D11 (the runtime's D3D11 work in a
// wait is what a V265 capture found interleaving with a gated swapchain call)
// and must not cover on Vulkan: a wait submits nothing on a Vulkan queue, and
// SteamVR blocks the presenter's wait a whole throttled period - 27.8 ms at
// 72 Hz - so a gate held across it starves every swapchain call the
// application makes in the meantime. No Man's Sky spent 26-382 ms in each
// and hung inside OpenComposite's own queue submission.
template <typename Call>
[[nodiscard]] auto with_runtime_entry_for_wait(
    const std::shared_ptr<SessionState>& session, Call&& call)
    -> decltype(call()) {
    return with_runtime_entry(
        session && session->graphics_binding == SessionGraphicsBinding::vulkan
            ? nullptr
            : session.get(),
        std::forward<Call>(call));
}

enum class PrivateOwnershipPhase {
    idle,
    acquired,
    waited,
    release_pending,
};

struct PrivateSwapchainState {
    XrSwapchain handle{XR_NULL_HANDLE};
    PrivateOwnershipPhase phase{PrivateOwnershipPhase::idle};
    std::uint32_t acquired_index{};
};

// Each output alternates between private swapchains so the application can
// release frame N+1's output while the presenter still holds frame N's
// submission. A composition layer names a swapchain rather than an image
// index, and the runtime binds whichever image was released last when
// xrEndFrame runs, so one shared swapchain would repoint a submission the
// presenter has not finished with at the newer image.
//
// What makes a slot safe to reuse is retirement, not dequeue.
// outstanding_presenter_submissions is decremented only after the downstream
// xrEndFrame has returned, so a submission still counted may be sitting in the
// queue or inside the runtime; one that is no longer counted has had its image
// bound. The application is admitted at a fixed count of un-retired
// submissions, and a ring needs one slot for every submission of that output
// which can still be un-retired at that moment.
//
// The current output always needs two. The synthetic needs two with the
// deeper pipeline: at the shallow admission bound the previous pair's
// synthetic has always retired by the time the application is admitted, and at
// the deeper bound it has not. It needs two with 3X as well, one for each of
// the frame's two synthetics; both have retired by the next admission, so
// the same two serve every frame.
constexpr std::size_t kCurrentSlotCount = 2;
constexpr std::size_t kSyntheticSlotCountShallow = 1;
constexpr std::size_t kSyntheticSlotCountDeep = 2;
constexpr std::size_t kPrivateRingSlotMax = 2;

// DCS Control (0034): a second synthetic slot being made on a thread of its
// own (see SessionState::lazy_second_synthetic).
struct LazySyntheticSlot;
// DCS Control (0050): frame generation being armed on a thread of its own
// (see arm_frame_generation_async).
struct AsyncArmState;

struct FrameGenerationSwapchainState {
    std::array<PrivateSwapchainState, kCurrentSlotCount> current{};
    // Destination images are addressed by a flat index across every slot, so
    // slot s image i is s * images_per_slot + i. Both rings are addressed this
    // way, by the synthesizer and by the D3D11 interop.
    std::uint32_t current_images_per_slot{};
    std::size_t current_slot{};
    std::array<PrivateSwapchainState, kPrivateRingSlotMax> synthetic{};
    std::uint32_t synthetic_images_per_slot{};
    std::size_t synthetic_slot_count{kSyntheticSlotCountShallow};
    std::size_t synthetic_slot{};
    std::shared_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    std::shared_ptr<xrfg::SwapchainInterop> interop;
    // DCS VR Control (0008): the Dispatch::visibility_mask_version whose
    // masks the synthesizer has (0: none yet).
    std::uint32_t visibility_mask_version{};
    // DCS Control (0034): what the private swapchains were made with (the
    // second synthetic slot is made the same way, later), and that slot's
    // creation once started. Under the swapchain's call_mutex.
    XrSwapchainCreateInfo private_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    std::shared_ptr<LazySyntheticSlot> lazy_slot;
};

// DCS VR Control (0004): harvested whenever the synthesizer times (with
// logging, or under adaptive 2X/3X - see synthesis_gpu_timing_wanted), and
// each total added to the session's layer_gpu_ns, the layer's own GPU cost
// that adaptive control adds to the application's. nvidia_gpu_total now
// carries the total in its dur_us column as well as in b: it read 0 there,
// which made a log look as if synthesis was never timed.
//
// DCS VR Control (0006): only the shader work goes into layer_gpu_ns - the
// pack and the final draw (xrfg::latency::split_synthesis_gpu_time). The two
// eyes' optical flow runs on the NVIDIA optical-flow engine while the queue
// waits for it, which costs the application's rendering nothing, and counting
// that wait made a live DCS flight's synthesis read 7.4 ms for 1.5 ms of
// shader work - pushing adaptive control towards 3X. The waits go into
// layer_optical_flow_ns, logged beside it (adaptive_throughput result=3).
// DCS Control (0032): and into layer_synthesis_gpu_ns, where given, the same
// shader work again, kept apart from the D3D11 bridge's copies.
void log_completed_nvidia_gpu_timings(
    std::atomic<std::int64_t>* layer_gpu_ns,
    std::atomic<std::int64_t>* layer_optical_flow_ns,
    const std::shared_ptr<xrfg::D3D12FrameSynthesizer>& synthesizer,
    std::atomic<std::int64_t>* layer_synthesis_gpu_ns = nullptr) noexcept {
    if (!synthesizer) {
        return;
    }
    for (;;) {
        xrfg::D3D12NvidiaGpuTiming timing{};
        const HRESULT result =
            synthesizer->consume_nvidia_gpu_timing(&timing);
        if (result == S_FALSE) {
            return;
        }
        if (FAILED(result)) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::nvidia_gpu_total,
                result);
            return;
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::nvidia_gpu_stages,
            timing.eye_count,
            timing.pack_microseconds,
            timing.eye0_microseconds,
            timing.eye1_microseconds);
        const auto split = xrfg::latency::split_synthesis_gpu_time(
            timing.pack_microseconds,
            timing.eye0_microseconds,
            timing.eye1_microseconds,
            timing.composition_microseconds,
            timing.total_microseconds);
        if (layer_gpu_ns != nullptr) {
            layer_gpu_ns->fetch_add(split.shader);
        }
        if (layer_synthesis_gpu_ns != nullptr) {
            layer_synthesis_gpu_ns->fetch_add(split.shader);
        }
        if (layer_optical_flow_ns != nullptr) {
            layer_optical_flow_ns->fetch_add(split.optical_flow_wait);
        }
        xrfg::bridge_flight_logger().timed_event(
            xrfg::BridgeFlightOperation::nvidia_gpu_total,
            0,
            timing.total_microseconds,
            timing.composition_microseconds,
            timing.total_microseconds,
            timing.current_serial);
        // When the GPU actually began and ended this pair's synthesis, on
        // the log's own timeline, so it can be compared directly with the
        // internal_end_frame that handed the synthetic to the runtime.
        if (timing.gpu_begin_qpc != 0 && timing.gpu_end_qpc != 0) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::synthesis_gpu_span,
                static_cast<std::int64_t>(timing.total_microseconds),
                static_cast<std::uint64_t>(
                    xrfg::bridge_flight_logger().microseconds_for_counter(
                        static_cast<std::int64_t>(timing.gpu_begin_qpc))),
                static_cast<std::uint64_t>(
                    xrfg::bridge_flight_logger().microseconds_for_counter(
                        static_cast<std::int64_t>(timing.gpu_end_qpc))),
                timing.current_serial);
        }
    }
}

// DCS VR Control (0004): synthesis is timed on the GPU for the log, and under
// adaptive 2X/3X, whose GPU evidence includes it. Read when a swapchain's
// synthesizer is made: adaptive turned on later, live, goes without the
// synthesis part until the swapchains are made again.
[[nodiscard]] bool synthesis_gpu_timing_wanted() noexcept {
    return xrfg::bridge_flight_logger().enabled() ||
        xrfg::implicit_layer::read_adaptive_frame_gen(current_layer_directory());
}

struct SwapchainState;

enum class SwapchainEligibilityReason : std::int64_t {
    ready = 0,
    no_d3d12_binding = 1,
    incomplete_enumeration = 2,
    invalid_d3d12_image = 3,
    ambiguous_attachment_usage = 4,
    protected_content = 5,
    history_initialize_failed = 6,
    depth_only = 7,
    static_image = 8,
    unsupported_face_count = 9,
    missing_dispatch_or_history = 10,
    current_private_swapchain_failed = 11,
    synthetic_private_swapchain_failed = 12,
    synthesis_initialize_failed = 13,
    exception = 14,
    d3d11_interop_initialize_failed = 15,
    invalid_d3d11_image = 16,
    awaiting_projection_use = 17,
    budget_exhausted = 18,
    vulkan_interop_initialize_failed = 19,
    unsupported_vulkan_format = 20,
    invalid_vulkan_image = 21,
    vulkan_support_off = 22,
    // The runtime refused a private swapchain while the session was arming
    // with the deeper pipeline; it fell back to the shallow depth and armed
    // again. `detail` is the runtime's refusal, `auxiliary` the session.
    deep_pipeline_fallback = 23,
    // DCS VR Control (0006): the D3D12 history ring (on a bridged D3D11
    // session, a full-size copy of each image) is taken when the swapchain
    // first arms, not at enumeration (24, `detail` the image count), and
    // given back when the swapchain is declined or the session's budget is
    // (25). A swapchain no projection layer ever names never holds one.
    history_created = 24,
    history_released = 25,
};

void log_swapchain_eligibility(
    const std::shared_ptr<SwapchainState>& state,
    SwapchainEligibilityReason reason,
    std::uint64_t detail = 0,
    std::uint64_t auxiliary = 0) noexcept;

struct SwapchainState {
    SwapchainState(
        std::shared_ptr<SessionState> owner,
        const XrSwapchainCreateInfo& input_create_info)
        : session(std::move(owner)),
          create_info(input_create_info) {
        create_info.next = nullptr;
    }

    std::shared_ptr<SessionState> session;
    XrSwapchain handle{XR_NULL_HANDLE};
    XrSwapchainCreateInfo create_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    // OpenXR permits acquire/wait/release calls from different threads. Keep the
    // downstream call and the matching ownership bookkeeping in one total order.
    std::mutex call_mutex;
    std::mutex mutex;
    std::deque<std::uint32_t> acquired_indices;
    // How many of acquired_indices, from the front, the application has
    // waited on. A release always takes the front, and only a waited one.
    // This mirrors the runtime's own queue exactly as long as every
    // acquire, wait and release passes through here, which they do; so it
    // is never cleared behind the application's back, because on the D3D11
    // bridge it also decides which shared texture is copied into the
    // runtime's image at release, and losing it shows the runtime images
    // nothing was ever written into (Ready or Not's VR mod acquires its
    // first image before xrBeginSession and keeps one acquired ahead).
    std::size_t waited_count{};
    bool ownership_tracking_valid{true};
    std::optional<std::uint32_t> last_released_index;
    std::shared_ptr<xrfg::D3D12SwapchainHistory> d3d12_history;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Texture2D>> enumerated_d3d11_images;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> enumerated_d3d12_images;
    // On a bridged D3D11 session (SessionState::d3d11_bridge): the shared
    // textures the application renders into and the copies into the
    // runtime's images. enumerated_d3d12_images are then the shared
    // textures, which is what the D3D12 history captures from.
    std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
    // Not owned: a VkImage is a handle the application's device owns, and
    // the layer holds nothing that keeps it alive.
    std::vector<VkImage> enumerated_vulkan_images;
    std::optional<xrfg::D3D12HistoryCaptureTicket> last_released_capture;
    std::shared_ptr<const xrfg::DlssMotionVectorSet> last_released_motion_vectors;
    std::shared_ptr<FrameGenerationSwapchainState> frame_generation;
    // Generation costs three runtime swapchains, and a swapchain that never
    // reaches a projection layer never spends them: an application's UI quads
    // and its stereo views are indistinguishable at enumeration time, so the
    // decision waits until xrEndFrame names this swapchain as a projection
    // view. Guarded by call_mutex.
    bool generation_eligible_pending{};
    std::uint32_t enumerated_image_count{};
    // An attempt that failed for its own reasons -- synthesis, interop -- is
    // not retried every frame. Cleared whenever the history is rebuilt, which
    // is the point at which the images themselves changed.
    bool generation_declined{};
    // DCS Control (0050): `[ofxr] async_arm`: the arming running on a thread
    // of its own (under mutex), and, once one failed, arming on the frame
    // path again for this swapchain (under call_mutex).
    std::shared_ptr<AsyncArmState> async_arm;
    bool async_arm_failed{};
    // DCS VR Control (0008): a lazy bridged swapchain (`[ofxr]
    // lazy_runtime_swapchains`). The application's handle names no runtime
    // swapchain: it is the layer's own (this state's address with the low
    // bit set, which no runtime's aligned pointer has), its
    // acquire/wait/release are answered here over the bridge's shared
    // textures (D3D11BridgeSwapchain virtual mode), and a runtime swapchain
    // of its shape exists only while frames name the application's swapchain
    // directly: made at the first such frame's catch-up (catch_up_lazy),
    // named in its place on the way down (translate_lazy_swapchains), and
    // given back once none has for SessionState::lazy_runtime_reclaim
    // (reclaim_lazy_runtimes). While frame generation shows every frame
    // through the private swapchains - DCS World's case - the runtime holds
    // no image of the application's swapchain at all. `active` is set at
    // creation and never changes; next_acquire is guarded by mutex, the rest
    // by lazy_mutex (taken before the bridge's own lock, never after).
    struct LazyRuntime {
        bool active{};
        // DCS VR Control (0008): `[ofxr] history_in_place`, read at creation
        // (see ensure_swapchain_history).
        bool history_in_place{};
        std::uint32_t next_acquire{};
        XrSwapchain runtime{XR_NULL_HANDLE};
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> runtime_images;
        // DCS Control (0016): an image of `runtime` acquired by catch_up_lazy
        // whose bounded wait timed out or failed. It is never released
        // unwaited; the next catch-up waits for it instead of acquiring.
        bool unwaited{};
        std::uint32_t unwaited_index{};
        // DCS Control (0042): `runtime` has had an image copied into and
        // released. Until then no frame may name it (the runtime would be
        // handed a swapchain with no released image): the layers naming it
        // go down without it.
        bool released_any{};
        std::chrono::steady_clock::time_point last_used{};
        // Downstream submissions naming it that are in flight; it is not
        // given back under one.
        std::uint32_t pins{};
        std::uint32_t creations{};
    } lazy;
    std::mutex lazy_mutex;
};

void log_swapchain_eligibility(
    const std::shared_ptr<SwapchainState>& state,
    SwapchainEligibilityReason reason,
    std::uint64_t detail,
    std::uint64_t auxiliary) noexcept {
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::swapchain_eligibility,
        static_cast<std::int64_t>(reason),
        state ? handle_value(state->handle) : 0,
        detail,
        auxiliary);
}

std::mutex g_state_mutex;
std::unordered_map<XrInstance, std::shared_ptr<Dispatch>> g_instances;
std::unordered_map<XrSession, std::shared_ptr<SessionState>> g_sessions;
std::unordered_map<XrSwapchain, std::shared_ptr<SwapchainState>> g_swapchains;

template <typename Function>
[[nodiscard]] XrResult guard_c_api_boundary(Function&& function) noexcept {
    try {
        return function();
    } catch (const std::bad_alloc&) {
        return XR_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

[[nodiscard]] std::shared_ptr<Dispatch> find_dispatch(XrInstance instance) {
    std::scoped_lock lock(g_state_mutex);
    const auto iterator = g_instances.find(instance);
    return iterator == g_instances.end() ? nullptr : iterator->second;
}

[[nodiscard]] std::shared_ptr<SessionState> find_session(XrSession session) {
    std::scoped_lock lock(g_state_mutex);
    const auto iterator = g_sessions.find(session);
    return iterator == g_sessions.end() ? nullptr : iterator->second;
}

[[nodiscard]] std::shared_ptr<SwapchainState> find_swapchain(XrSwapchain swapchain) {
    std::scoped_lock lock(g_state_mutex);
    const auto iterator = g_swapchains.find(swapchain);
    return iterator == g_swapchains.end() ? nullptr : iterator->second;
}

[[nodiscard]] std::vector<std::shared_ptr<SwapchainState>> find_swapchains(
    const std::shared_ptr<SessionState>& session) {
    std::vector<std::shared_ptr<SwapchainState>> matches;
    std::scoped_lock lock(g_state_mutex);
    for (const auto& [handle, state] : g_swapchains) {
        (void)handle;
        if (state->session == session) {
            matches.push_back(state);
        }
    }
    return matches;
}

[[nodiscard]] std::vector<std::shared_ptr<SwapchainState>> find_swapchains(
    const std::shared_ptr<Dispatch>& dispatch) {
    std::vector<std::shared_ptr<SwapchainState>> matches;
    std::scoped_lock lock(g_state_mutex);
    for (const auto& [handle, state] : g_swapchains) {
        (void)handle;
        if (state->session->dispatch == dispatch) {
            matches.push_back(state);
        }
    }
    return matches;
}

// Submit the held-back current copy without waiting for anything.
//
// The copy is the real frame's own content, deferred to keep it off the
// synthetic's critical path, and it is not signalled until something submits
// it. It has to go out at frame start, with the whole frame ahead of it:
// submitted about fifteen milliseconds later instead, the real frame's
// hand-over landed on pixels still in flight and its xrEndFrame went from the
// 0.69-0.75 ms of a copy that is already done to 2.5 ms of blocking.
//
// That block is subtracted from the interval before the synthetic, and that
// interval is what decides whether the synthetic gets a scanout at all. Per
// submission, over 1146 synthetics: the ones the compositor presented arrived a
// median 11.032 ms after the previous frame, the ones it dropped 9.568 ms, and
// 99.9% of the dropped ones followed a real frame that had been presented - two
// frames inside one scanout, second one loses. Restoring the early flush took
// realCall 2.510 -> 1.324 ms, the interval 9.648 -> 10.432 ms, and the share of
// synthetics reaching the headset from 15.0% to 62.6%.
//
// This submits and returns; it never blocks.
[[nodiscard]] HRESULT flush_session_pending_copies(
    const std::shared_ptr<SessionState>& session) noexcept {
    try {
        HRESULT aggregate = S_OK;
        for (const auto& swapchain : find_swapchains(session)) {
            std::shared_ptr<FrameGenerationSwapchainState> generation;
            {
                std::scoped_lock lock(swapchain->mutex);
                generation = swapchain->frame_generation;
            }
            if (!generation || !generation->synthesizer) {
                continue;
            }
            const HRESULT result =
                // No consumer queue: this only submits the copy so it has
                // the whole frame to complete in. The join that names a
                // value happens later, at the presenter.
                generation->synthesizer->flush_current_copy(nullptr, 0);
            if (FAILED(result)) {
                aggregate = result;
            }
        }
        return aggregate;
    } catch (...) {
        return E_FAIL;
    }
}

[[nodiscard]] std::vector<std::shared_ptr<SessionState>> find_sessions(
    const std::shared_ptr<Dispatch>& dispatch) {
    std::vector<std::shared_ptr<SessionState>> matches;
    std::scoped_lock lock(g_state_mutex);
    for (const auto& [handle, state] : g_sessions) {
        (void)handle;
        if (state->dispatch == dispatch) {
            matches.push_back(state);
        }
    }
    return matches;
}

[[nodiscard]] bool start_continuous_presenter(
    const std::shared_ptr<SessionState>& state,
    std::shared_ptr<GeneratedFrameEndInfo> seed_frame = nullptr,
    bool preserve_virtual_timeline = false,
    std::optional<XrFrameState> adopted_frame_state = std::nullopt) noexcept;
void stop_continuous_presenter(
    const std::shared_ptr<SessionState>& state) noexcept;
[[nodiscard]] bool continuous_presenter_active(
    const std::shared_ptr<SessionState>& state) noexcept;
// Prevent new enqueues, finish queued/in-flight submissions, then retire any
// autonomous repeat before invalidating an application-owned handle.
struct PresenterResourceLifetimeGuard {
    explicit PresenterResourceLifetimeGuard(const std::shared_ptr<SessionState>& state);
    std::unique_lock<std::mutex> frame_lock;
    std::unique_lock<std::timed_mutex> content_lock;
};
void schedule_generation_quarantine(
    const std::shared_ptr<SessionState>& state,
    GenerationQuarantineReason reason,
    std::uint64_t detail = 0) noexcept;
void clear_generation_continuity(
    const std::shared_ptr<SessionState>& state) noexcept;
void enter_generation_quarantine(
    const std::shared_ptr<SessionState>& state,
    GenerationQuarantineReason reason,
    std::uint64_t detail = 0) noexcept;
[[nodiscard]] XrDuration virtual_display_period(
    XrDuration period,
    std::uint32_t frames) noexcept;
[[nodiscard]] XrTime add_display_duration(
    XrTime time,
    XrDuration duration) noexcept;

void drain_swapchain_gpu(const std::shared_ptr<SwapchainState>& state) noexcept {
    const auto flight_token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::gpu_drain,
        state && state->session ? handle_value(state->session->handle) : 0);
    try {
        std::scoped_lock gpu_lock(state->session->gpu_mutex);
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::shared_ptr<FrameGenerationSwapchainState> generation;
        {
            std::scoped_lock lock(state->mutex);
            history = state->d3d12_history;
            generation = state->frame_generation;
        }
        HRESULT result = S_OK;
        if (generation && generation->synthesizer) {
            result = generation->synthesizer->wait_for_idle();
        }
        if (history) {
            const HRESULT history_result = history->wait_for_idle();
            if (SUCCEEDED(result)) {
                result = history_result;
            }
        }
        if (generation && generation->interop) {
            const HRESULT interop_result =
                generation->interop->wait_for_idle();
            if (SUCCEEDED(result)) {
                result = interop_result;
            }
        }
        std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
        {
            std::scoped_lock lock(state->mutex);
            bridge = state->bridge;
        }
        if (bridge) {
            const HRESULT bridge_result = bridge->wait_for_idle();
            if (SUCCEEDED(result)) {
                result = bridge_result;
            }
        }
        xrfg::bridge_flight_logger().end(
            flight_token,
            xrfg::BridgeFlightOperation::gpu_drain,
            result);
    } catch (...) {
        xrfg::bridge_flight_logger().end(
            flight_token,
            xrfg::BridgeFlightOperation::gpu_drain,
            E_FAIL);
    }
}

[[nodiscard]] bool release_private_image(
    SessionState* session,
    const std::shared_ptr<Dispatch>& dispatch,
    PrivateSwapchainState& image) noexcept {
    try {
        if (image.handle == XR_NULL_HANDLE || image.phase == PrivateOwnershipPhase::idle) {
            return true;
        }
        if (!dispatch || dispatch->wait_swapchain_image == nullptr ||
            dispatch->release_swapchain_image == nullptr) {
            return false;
        }
        if (image.phase == PrivateOwnershipPhase::acquired) {
            XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            wait_info.timeout = XR_INFINITE_DURATION;
            const auto wait_token = xrfg::bridge_flight_logger().begin(
                xrfg::BridgeFlightOperation::private_swapchain_wait,
                handle_value(image.handle),
                image.acquired_index,
                static_cast<std::uint64_t>(image.phase));
            const XrResult wait_result = with_runtime_entry(session, [&] {
                return dispatch->wait_swapchain_image(image.handle, &wait_info);
            });
            xrfg::bridge_flight_logger().end(
                wait_token,
                xrfg::BridgeFlightOperation::private_swapchain_wait,
                wait_result,
                handle_value(image.handle),
                image.acquired_index,
                static_cast<std::uint64_t>(image.phase));
            if (wait_result != XR_SUCCESS && wait_result != XR_SESSION_LOSS_PENDING) {
                return false;
            }
            image.phase = PrivateOwnershipPhase::waited;
        }
        XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        const auto release_token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::private_swapchain_release,
            handle_value(image.handle),
            image.acquired_index,
            static_cast<std::uint64_t>(image.phase));
        const XrResult release_result = with_runtime_entry(session, [&] {
            return dispatch->release_swapchain_image(image.handle, &release_info);
        });
        xrfg::bridge_flight_logger().end(
            release_token,
            xrfg::BridgeFlightOperation::private_swapchain_release,
            release_result,
            handle_value(image.handle),
            image.acquired_index,
            static_cast<std::uint64_t>(image.phase));
        if (XR_FAILED(release_result)) {
            image.phase = PrivateOwnershipPhase::release_pending;
            return false;
        }
        image.phase = PrivateOwnershipPhase::idle;
        return true;
    } catch (...) {
        return false;
    }
}

// DCS Control (0034): waits for a second synthetic slot's creation to end
// and destroys what it made if the ring never took it. Defined below.
void retire_lazy_synthetic_slot(
    const std::shared_ptr<Dispatch>& dispatch, LazySyntheticSlot& slot) noexcept;
// DCS Control (0050): waits for an arming thread to end and destroys what it
// made if no frame took it in. Defined below.
void retire_async_arm(const std::shared_ptr<SwapchainState>& state) noexcept;

void destroy_frame_generation_swapchains(
    const std::shared_ptr<SwapchainState>& state) noexcept {
    retire_async_arm(state); // DCS Control (0050)
    try {
        std::shared_ptr<FrameGenerationSwapchainState> generation;
        {
            std::scoped_lock lock(state->mutex);
            generation = std::move(state->frame_generation);
        }
        if (!generation || !state->session || !state->session->dispatch) {
            return;
        }

        const auto& dispatch = state->session->dispatch;
        if (generation->lazy_slot) {
            retire_lazy_synthetic_slot(dispatch, *generation->lazy_slot);
        }
        for (PrivateSwapchainState& image : generation->synthetic) {
            static_cast<void>(
                release_private_image(state->session.get(), dispatch, image));
        }
        for (PrivateSwapchainState& image : generation->current) {
            static_cast<void>(
                release_private_image(state->session.get(), dispatch, image));
        }
        if (dispatch->destroy_swapchain == nullptr) {
            return;
        }
        // A ring shorter than its maximum leaves the unused slots null, and
        // the loop below already skips those.
        std::array<PrivateSwapchainState*,
                   kPrivateRingSlotMax + kCurrentSlotCount> owned{};
        for (std::size_t slot = 0; slot < kPrivateRingSlotMax; ++slot) {
            owned[slot] = &generation->synthetic[slot];
        }
        for (std::size_t slot = 0; slot < kCurrentSlotCount; ++slot) {
            owned[kPrivateRingSlotMax + slot] = &generation->current[slot];
        }
        for (PrivateSwapchainState* image : owned) {
            if (image->handle == XR_NULL_HANDLE) {
                continue;
            }
            static_cast<void>(dispatch->destroy_swapchain(image->handle));
            image->handle = XR_NULL_HANDLE;
        }
    } catch (...) {
    }
}

[[nodiscard]] std::optional<D3D12_RESOURCE_STATES> required_release_state(
    const SwapchainState& state) noexcept {
    const bool is_color =
        (state.create_info.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    const bool is_depth =
        (state.create_info.usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
    if (is_color == is_depth) {
        return std::nullopt;
    }
    return is_color ? D3D12_RESOURCE_STATE_RENDER_TARGET
                    : D3D12_RESOURCE_STATE_DEPTH_WRITE;
}

struct CreatedPrivateSwapchain {
    PrivateSwapchainState state;
    std::vector<ID3D12Resource*> d3d12_resources;
    std::vector<ID3D11Texture2D*> d3d11_resources;
    std::vector<VkImage> vulkan_resources;
};

[[nodiscard]] bool create_private_swapchain(
    const std::shared_ptr<SwapchainState>& state,
    const XrSwapchainCreateInfo& create_info,
    CreatedPrivateSwapchain* output,
    XrResult* refusal = nullptr) {
    if (refusal != nullptr) {
        *refusal = XR_SUCCESS;
    }
    if (!state || !state->session || !state->session->dispatch || output == nullptr) {
        return false;
    }
    const auto& dispatch = state->session->dispatch;
    XrSwapchain handle = XR_NULL_HANDLE;
    XrResult result = dispatch->create_swapchain(
        state->session->handle,
        &create_info,
        &handle);
    if (XR_FAILED(result) || handle == XR_NULL_HANDLE) {
        // Which error the runtime gave separates a budget it will not exceed
        // from a create info it rejects outright, and only the first is worth
        // handing the whole session's private swapchains back for.
        if (refusal != nullptr) {
            *refusal = XR_FAILED(result) ? result : XR_ERROR_RUNTIME_FAILURE;
        }
        return false;
    }

    std::uint32_t image_count = 0;
    result = dispatch->enumerate_swapchain_images(handle, 0, &image_count, nullptr);
    if (XR_FAILED(result) || image_count == 0) {
        dispatch->destroy_swapchain(handle);
        return false;
    }

    if (state->session->graphics_binding == SessionGraphicsBinding::vulkan) {
        std::vector<XrSwapchainImageVulkanKHR> images(image_count);
        for (auto& image : images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
            image.next = nullptr;
            image.image = VK_NULL_HANDLE;
        }
        result = dispatch->enumerate_swapchain_images(
            handle,
            image_count,
            &image_count,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        if (XR_FAILED(result) || image_count != images.size()) {
            dispatch->destroy_swapchain(handle);
            return false;
        }
        output->vulkan_resources.resize(image_count);
        for (std::uint32_t index = 0; index < image_count; ++index) {
            if (images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR ||
                images[index].image == VK_NULL_HANDLE) {
                dispatch->destroy_swapchain(handle);
                output->vulkan_resources.clear();
                return false;
            }
            output->vulkan_resources[index] = images[index].image;
        }
    } else if (state->session->graphics_binding == SessionGraphicsBinding::d3d11) {
        std::vector<XrSwapchainImageD3D11KHR> images(image_count);
        for (auto& image : images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
            image.next = nullptr;
        }
        result = dispatch->enumerate_swapchain_images(
            handle,
            image_count,
            &image_count,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        if (XR_FAILED(result) || image_count != images.size()) {
            dispatch->destroy_swapchain(handle);
            return false;
        }
        output->d3d11_resources.resize(image_count);
        for (std::uint32_t index = 0; index < image_count; ++index) {
            if (images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR ||
                images[index].texture == nullptr) {
                dispatch->destroy_swapchain(handle);
                output->d3d11_resources.clear();
                return false;
            }
            output->d3d11_resources[index] = images[index].texture;
        }
    } else {
        std::vector<XrSwapchainImageD3D12KHR> images(image_count);
        for (auto& image : images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
            image.next = nullptr;
        }
        result = dispatch->enumerate_swapchain_images(
            handle,
            image_count,
            &image_count,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
        if (XR_FAILED(result) || image_count != images.size()) {
            dispatch->destroy_swapchain(handle);
            return false;
        }
        output->d3d12_resources.resize(image_count);
        for (std::uint32_t index = 0; index < image_count; ++index) {
            if (images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR ||
                images[index].texture == nullptr) {
                dispatch->destroy_swapchain(handle);
                output->d3d12_resources.clear();
                return false;
            }
            output->d3d12_resources[index] = images[index].texture;
        }
    }
    output->state.handle = handle;
    return true;
}

// DCS Control (0034): the second synthetic slot of a ring made with one,
// created on a thread of its own so that no application thread ever waits on
// a swapchain creation (a full-size image set takes the runtime tens of
// milliseconds). The thread fills `created` and sets `done`; the
// application's xrEndFrame thread takes it into the ring
// (adopt_second_synthetic) under the swapchain's call_mutex, between two
// frames, and only then may a frame of three use it.
struct LazySyntheticSlot {
    std::mutex mutex;
    std::thread worker;
    bool started{};
    bool done{};
    bool succeeded{};
    bool adopted{};
    bool failure_logged{};
    XrResult refusal{XR_SUCCESS};
    CreatedPrivateSwapchain created;
    std::chrono::steady_clock::time_point started_at{};
    std::chrono::steady_clock::time_point finished_at{};

    LazySyntheticSlot() = default;
    LazySyntheticSlot(const LazySyntheticSlot&) = delete;
    LazySyntheticSlot& operator=(const LazySyntheticSlot&) = delete;
    // Normally joined by retire_lazy_synthetic_slot. Otherwise (the last
    // reference may be the thread's own) never joined from here: a slot the
    // ring never took is then left to the runtime's session teardown.
    ~LazySyntheticSlot() {
        if (worker.joinable()) {
            worker.detach();
        }
    }
};

void retire_lazy_synthetic_slot(
    const std::shared_ptr<Dispatch>& dispatch, LazySyntheticSlot& slot) noexcept {
    try {
        std::thread worker;
        {
            std::scoped_lock lock(slot.mutex);
            worker = std::move(slot.worker);
        }
        if (worker.joinable()) {
            if (worker.get_id() == std::this_thread::get_id()) {
                worker.detach();
                return;
            }
            worker.join();
        }
        std::scoped_lock lock(slot.mutex);
        if (slot.done && slot.succeeded && !slot.adopted &&
            slot.created.state.handle != XR_NULL_HANDLE && dispatch &&
            dispatch->destroy_swapchain != nullptr) {
            static_cast<void>(dispatch->destroy_swapchain(slot.created.state.handle));
        }
        slot.created.state.handle = XR_NULL_HANDLE;
        slot.adopted = true;
    } catch (...) {
    }
}

struct CreatedPrivateRing {
    std::array<CreatedPrivateSwapchain, kPrivateRingSlotMax> slots{};
    // Every slot's destination images end to end, in slot order, which is the
    // flat addressing both the synthesizer and the interops expect.
    std::vector<ID3D12Resource*> d3d12_resources;
    std::vector<ID3D11Texture2D*> d3d11_resources;
    std::vector<VkImage> vulkan_resources;
    std::uint32_t images_per_slot{};
    std::size_t slot_count{};
};

void destroy_private_ring(
    const std::shared_ptr<Dispatch>& dispatch,
    CreatedPrivateRing* ring) noexcept {
    if (ring == nullptr || !dispatch || dispatch->destroy_swapchain == nullptr) {
        return;
    }
    for (CreatedPrivateSwapchain& created : ring->slots) {
        if (created.state.handle == XR_NULL_HANDLE) {
            continue;
        }
        static_cast<void>(dispatch->destroy_swapchain(created.state.handle));
        created.state.handle = XR_NULL_HANDLE;
    }
}

[[nodiscard]] bool create_private_ring(
    const std::shared_ptr<SwapchainState>& state,
    const XrSwapchainCreateInfo& create_info,
    std::size_t slot_count,
    CreatedPrivateRing* output,
    XrResult* refusal = nullptr) {
    if (refusal != nullptr) {
        *refusal = XR_SUCCESS;
    }
    if (output == nullptr || slot_count == 0 ||
        slot_count > kPrivateRingSlotMax) {
        return false;
    }
    output->slot_count = slot_count;
    for (std::size_t slot = 0; slot < slot_count; ++slot) {
        if (!create_private_swapchain(
                state, create_info, &output->slots[slot], refusal)) {
            return false;
        }
        const CreatedPrivateSwapchain& created = output->slots[slot];
        const std::size_t count = !created.d3d12_resources.empty()
            ? created.d3d12_resources.size()
            : !created.d3d11_resources.empty()
                ? created.d3d11_resources.size()
                : created.vulkan_resources.size();
        // A flat destination index assumes one stride for every slot, so a
        // runtime that hands out different image counts is not usable here.
        if (count == 0 ||
            (slot != 0 && count != output->images_per_slot)) {
            return false;
        }
        output->images_per_slot = static_cast<std::uint32_t>(count);
        output->d3d12_resources.insert(
            output->d3d12_resources.end(),
            created.d3d12_resources.begin(),
            created.d3d12_resources.end());
        output->d3d11_resources.insert(
            output->d3d11_resources.end(),
            created.d3d11_resources.begin(),
            created.d3d11_resources.end());
        output->vulkan_resources.insert(
            output->vulkan_resources.end(),
            created.vulkan_resources.begin(),
            created.vulkan_resources.end());
    }
    return true;
}

// Publishes a created ring into the shared generation state.
void adopt_current_ring(
    const std::shared_ptr<FrameGenerationSwapchainState>& generation,
    CreatedPrivateRing& ring) noexcept {
    for (std::size_t slot = 0; slot < ring.slot_count; ++slot) {
        generation->current[slot] = ring.slots[slot].state;
        ring.slots[slot].state.handle = XR_NULL_HANDLE;
    }
    generation->current_images_per_slot = ring.images_per_slot;
    generation->current_slot = 0;
}

void adopt_synthetic_ring(
    const std::shared_ptr<FrameGenerationSwapchainState>& generation,
    CreatedPrivateRing& ring) noexcept {
    for (std::size_t slot = 0; slot < ring.slot_count; ++slot) {
        generation->synthetic[slot] = ring.slots[slot].state;
        ring.slots[slot].state.handle = XR_NULL_HANDLE;
    }
    generation->synthetic_images_per_slot = ring.images_per_slot;
    generation->synthetic_slot_count = ring.slot_count;
    generation->synthetic_slot = 0;
}

// How many synthetic slots this session needs. See the comment above
// kCurrentSlotCount: the deeper pipeline admits the application while the
// previous pair's synthetic is still un-retired, so it cannot share one.
// The synthesizer's backend for this session as it stands, and the
// initialisation with the fallback: NVIDIA first when configured, FidelityFX
// when NVIDIA cannot initialise here. `initialize` runs one attempt for the
// backend it is given and returns its HRESULT; the record either side of it
// is the synthesis_initialize B/E pair the creation paths always wrote, and
// the phase-I record between two attempts carries the NVIDIA failure. The
// fallback is silent towards the tray, which keeps showing what the user
// picked; a log always says which backend ran.
struct SynthesisInitializeRecord {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint64_t current_count{};
    std::uint64_t synthetic_count{};
    std::uint32_t array_size{};
};

// DCS Control (0053): `[diagnostics] hud_capture=N` (a developer key, with the
// flight log on): a new synthesizer's HUD captures go next to the log, N per
// eye for the whole process (one budget shared by every synthesizer).
void configure_hud_capture(xrfg::D3D12FrameSynthesizer& synthesizer) noexcept {
    const std::uint32_t limit = xrfg::bridge_flight_logger().hud_capture();
    if (limit == 0) {
        return;
    }
    try {
        static const auto budget = std::make_shared<xrfg::D3D12HudCaptureBudget>();
        xrfg::D3D12HudCaptureOptions options{};
        options.directory = xrfg::bridge_flight_logger().log_path().parent_path();
        options.limit = limit;
        options.budget = budget;
        static_cast<void>(synthesizer.set_hud_capture(options));
    } catch (...) {
    }
}

// DCS VR Control (0010): turns the smooth cursor on for a new synthesizer when
// the ini asks for it, with the game's own cursor images (loaded once a
// session; see load_dcs_cursor_templates). Logged as smooth_cursor result=2.
// DCS Control (0053): every new synthesizer passes here: its HUD captures too.
void configure_smooth_cursor(
    SessionState& session,
    xrfg::D3D12FrameSynthesizer& synthesizer) noexcept {
    configure_hud_capture(synthesizer); // DCS Control (0053)
    if (!session.smooth_cursor) {
        return;
    }
    try {
        xrfg::D3D12SmoothCursorOptions options{};
        xrfg::CursorTemplateSource source = xrfg::CursorTemplateSource::none;
        {
            std::scoped_lock lock(session.cursor_templates_mutex);
            if (!session.cursor_templates) {
                session.cursor_templates =
                    xrfg::load_dcs_cursor_templates(session.cursor_templates_directory);
            }
            options.templates = session.cursor_templates->templates;
            source = session.cursor_templates->source;
        }
        options.enabled = !options.templates.empty();
        // DCS VR Control (0011): with the flight log on, a few captures of
        // what the detection sees go next to it.
        if (xrfg::bridge_flight_logger().enabled()) {
            options.capture_directory = xrfg::bridge_flight_logger().log_path().parent_path();
        }
        const HRESULT result = synthesizer.set_smooth_cursor(options);
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::smooth_cursor,
            2,
            options.templates.size(),
            static_cast<std::uint64_t>(source),
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(result)));
    } catch (...) {
    }
}

// DCS Control (0038): under `[ofxr] parallel_eye_synthesis`, a synthesis
// queue for one application swapchain alone, made like the session's
// d3d12_synthesis_queue. DCS renders one swapchain per eye, and on one shared
// queue the second eye's pack waited behind the first eye's whole synthesis,
// the composition's wait for its optical flow included, so its flow could not
// start before the first eye's had finished. On queues of their own both
// eyes' flows go to the engine as soon as their packs are done, and the first
// eye's composition runs beside the second's flow. Measured on an RTX 5090
// (two 4800x4800 eyes, flow at 2400x2400), the pair is written about 0.9 ms
// (2X) to 1.3 ms (3X) sooner at the median. DCS Control (0057): level 2 (the
// flows in one order, for comparison) is gone.
// Null - the shared queue - when off or where the queue cannot be made.
[[nodiscard]] Microsoft::WRL::ComPtr<ID3D12CommandQueue> own_synthesis_queue(
    SessionState& session) noexcept {
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    if (session.parallel_eye_synthesis == 0 || !session.d3d12_synthesis_queue ||
        !session.d3d12_device) {
        return queue;
    }
    const D3D12_COMMAND_QUEUE_DESC description =
        session.d3d12_synthesis_queue->GetDesc();
    if (FAILED(session.d3d12_device->CreateCommandQueue(
            &description, IID_PPV_ARGS(queue.GetAddressOf())))) {
        queue.Reset();
    }
    return queue;
}

// DCS Control (0050): frame generation armed on a thread of its own (`[ofxr]
// async_arm`, see arm_frame_generation_async). What the thread is given -
// taken on the application's xrEndFrame thread when it starts, so it reads
// nothing of the session's that the frame path may change meanwhile - and
// what it leaves for that thread to apply when it takes the generation in:
// the history it made (published then, with the generation), a fallback
// from NVIDIA to FidelityFX, and the smooth cursor, which queues work of its
// own and is set then, under gpu_mutex. DCS Control (0057): 0038's
// optical-flow order (own_queue) is gone.
struct AsyncArmInputs {
    xrfg::D3D12OpticalFlowBackend backend{};
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options{};
    std::size_t synthetic_slots{};
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
    bool history_new{};
    bool nvidia_fell_back{};
};

template <typename Initialize>
[[nodiscard]] HRESULT initialize_synthesis_with_fallback(
    SessionState& session,
    const SynthesisInitializeRecord& record,
    Initialize&& initialize,
    AsyncArmInputs* async = nullptr) { // DCS Control (0050)
    xrfg::D3D12OpticalFlowBackend backend =
        async != nullptr ? async->backend : session.optical_flow_backend;
    if (async == nullptr && backend == xrfg::D3D12OpticalFlowBackend::nvidia &&
        session.nvidia_backend_unavailable) {
        backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
    }
    const xrfg::D3D12NvidiaOpticalFlowOptions& nvidia_options =
        async != nullptr ? async->nvidia_options : session.nvidia_options;
    const auto attempt = [&](xrfg::D3D12OpticalFlowBackend candidate) {
        const auto token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::synthesis_initialize,
            handle_value(session.handle),
            (static_cast<std::uint64_t>(record.width) << 32) | record.height,
            optical_flow_configuration_code(candidate, nvidia_options));
        const HRESULT result = initialize(candidate);
        xrfg::bridge_flight_logger().end(
            token,
            xrfg::BridgeFlightOperation::synthesis_initialize,
            result,
            record.current_count,
            record.synthetic_count,
            record.array_size);
        return result;
    };
    HRESULT result = attempt(backend);
    if (FAILED(result) && backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::synthesis_initialize,
            result,
            handle_value(session.handle),
            1,
            optical_flow_configuration_code(backend, nvidia_options));
        if (async != nullptr) {
            // DCS Control (0050): applied when the generation is taken in.
            async->nvidia_fell_back = true;
        } else {
            session.nvidia_backend_unavailable = true;
            session.optical_flow_backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
        }
        result = attempt(xrfg::D3D12OpticalFlowBackend::fidelity_fx);
    }
    return result;
}

[[nodiscard]] std::size_t synthetic_slot_count_for(
    const SessionState& session) noexcept {
    // DCS Control (0034): one until the second is first needed.
    if (session.two_slot_synthetic_ring && session.lazy_second_synthetic &&
        !session.second_synthetic_wanted.load()) {
        return kSyntheticSlotCountShallow;
    }
    return session.two_slot_synthetic_ring ? kSyntheticSlotCountDeep
                                           : kSyntheticSlotCountShallow;
}

// DCS VR Control (0006): the D3D12 path's history ring, taken when the
// swapchain first arms rather than when its images are enumerated. The ring
// holds a full-size copy per slot, and enumeration cannot tell a stereo
// view's swapchain from one no projection layer will ever name: DCS through
// Quad Views enumerates four quad-view swapchains that are never eligible
// (awaiting_projection_use for the whole session) and held ~132 MB of
// history for them. Nothing reads a history before its swapchain arms: the
// arming frame passes through, and the next frame's release is the first
// capture either way. Callers hold the swapchain's call_mutex and the
// session's gpu_mutex. S_FALSE: already there; a failure leaves none.
// DCS Control (0050): with `async` (a thread arming the swapchain, see
// AsyncArmInputs), the history is made but not published: it goes into
// async->history (history_new set), or the one published already does; the
// caller's gpu_mutex is then not held (nothing here queues GPU work).
[[nodiscard]] HRESULT ensure_swapchain_history(
    const std::shared_ptr<SwapchainState>& state,
    AsyncArmInputs* async = nullptr) noexcept {
    try {
        std::vector<ID3D12Resource*> resources;
        {
            std::scoped_lock lock(state->mutex);
            if (state->d3d12_history) {
                if (async != nullptr) {
                    async->history = state->d3d12_history;
                }
                return S_FALSE;
            }
            for (const auto& image : state->enumerated_d3d12_images) {
                resources.push_back(image.Get());
            }
        }
        const auto release_state = required_release_state(*state);
        const bool protected_content =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
        if (!release_state ||
            *release_state != D3D12_RESOURCE_STATE_RENDER_TARGET ||
            protected_content || resources.empty() ||
            std::find(resources.begin(), resources.end(), nullptr) !=
                resources.end() ||
            state->session->d3d12_device == nullptr ||
            state->session->d3d12_queue == nullptr) {
            return E_INVALIDARG;
        }
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        // DCS VR Control (0008): a lazy swapchain's history reads its shared
        // textures in place (`[ofxr] history_in_place`): the layer answers
        // its acquire and never hands out a texture synthesis still holds
        // (acquire_lazy_image), and the application's next write of a
        // texture waits for synthesis's reads of it (on the synthesis queue)
        // through the read-retired hook.
        std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
        {
            std::scoped_lock lock(state->mutex);
            bridge = state->bridge;
        }
        const bool in_place = state->lazy.active && state->lazy.history_in_place &&
            bridge;
        const HRESULT result = in_place
            ? history->initialize_in_place(
                  state->session->d3d12_device.Get(),
                  state->session->d3d12_queue.Get(),
                  std::span<ID3D12Resource* const>(resources.data(), resources.size()),
                  D3D12_RESOURCE_STATE_COMMON)
            : history->initialize(
                  state->session->d3d12_device.Get(),
                  state->session->d3d12_queue.Get(),
                  std::span<ID3D12Resource* const>(resources.data(), resources.size()),
                  *release_state);
        if (FAILED(result)) {
            return result;
        }
        if (in_place) {
            // Once every read of a texture is queued, the application's next
            // write of it waits for them (D3D11BridgeSwapchain::before_write).
            history->set_read_retired_hook(
                [weak = std::weak_ptr<xrfg::D3D11BridgeSwapchain>(bridge)](
                    std::uint32_t source_index,
                    ID3D12Fence* completion_fence,
                    std::uint64_t completion_value) {
                    if (auto owner = weak.lock()) {
                        owner->note_external_read(
                            source_index, completion_fence, completion_value);
                    }
                });
            // 13: the history reads the shared textures in place. b the
            // textures.
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                13,
                handle_value(state->handle),
                resources.size(),
                0);
        }
        if (async != nullptr) {
            // DCS Control (0050): published with the generation.
            async->history = std::move(history);
            async->history_new = true;
        } else {
            std::scoped_lock lock(state->mutex);
            state->d3d12_history = std::move(history);
            state->last_released_capture.reset();
            state->last_released_motion_vectors.reset();
        }
        log_swapchain_eligibility(
            state,
            SwapchainEligibilityReason::history_created,
            resources.size(),
            (static_cast<std::uint64_t>(state->enumerated_image_count) << 32) |
                state->create_info.arraySize);
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }
}

// DCS VR Control (0006): a swapchain that will not generate gives its history
// back. Callers hold call_mutex and have drained the swapchain's GPU work.
void release_swapchain_history(
    const std::shared_ptr<SwapchainState>& state) noexcept {
    try {
        std::shared_ptr<xrfg::D3D12SwapchainHistory> retired;
        {
            std::scoped_lock lock(state->mutex);
            if (state->session->graphics_binding != SessionGraphicsBinding::d3d12 ||
                !state->d3d12_history || state->frame_generation) {
                return;
            }
            retired = std::move(state->d3d12_history);
            state->last_released_capture.reset();
            state->last_released_motion_vectors.reset();
        }
        static_cast<void>(retired->wait_for_idle());
        retired.reset();
        log_swapchain_eligibility(
            state, SwapchainEligibilityReason::history_released);
    } catch (...) {
    }
}

[[nodiscard]] std::shared_ptr<FrameGenerationSwapchainState>
create_d3d12_frame_generation_swapchains(
    const std::shared_ptr<SwapchainState>& state,
    SwapchainEligibilityReason* failure_reason,
    std::uint64_t* failure_detail,
    AsyncArmInputs* async = nullptr) { // DCS Control (0050)
    CreatedPrivateRing current;
    CreatedPrivateRing synthetic;
    if (failure_reason != nullptr) {
        *failure_reason = SwapchainEligibilityReason::exception;
    }
    if (failure_detail != nullptr) {
        *failure_detail = 0;
    }
    try {
        // DCS VR Control (0006): taken now, on first use; see
        // ensure_swapchain_history.
        if (const HRESULT history_result = ensure_swapchain_history(state, async);
            FAILED(history_result) && history_result != E_INVALIDARG) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::history_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::uint32_t>(history_result));
            }
            return nullptr;
        }
        // DCS Control (0050): on an arming thread, the history it made (not
        // published yet) or the one that was.
        const std::shared_ptr<xrfg::D3D12SwapchainHistory> history =
            async != nullptr ? async->history : state->d3d12_history;
        const auto& dispatch = state->session->dispatch;
        const bool is_color =
            (state->create_info.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0;
        const bool is_depth =
            (state->create_info.usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
        const bool protected_content =
            (state->create_info.createFlags & XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
        const bool static_image =
            (state->create_info.createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
        if (!is_color || is_depth || protected_content || static_image ||
            state->create_info.faceCount != 1 ||
            state->session->handle == XR_NULL_HANDLE ||
            dispatch->create_swapchain == nullptr ||
            dispatch->destroy_swapchain == nullptr ||
            dispatch->enumerate_swapchain_images == nullptr ||
            state->session->d3d12_device == nullptr ||
            state->session->d3d12_queue == nullptr ||
            !history) {
            if (failure_reason != nullptr) {
                *failure_reason = protected_content
                    ? SwapchainEligibilityReason::protected_content
                    : static_image
                        ? SwapchainEligibilityReason::static_image
                        : state->create_info.faceCount != 1
                            ? SwapchainEligibilityReason::unsupported_face_count
                            : SwapchainEligibilityReason::missing_dispatch_or_history;
            }
            return nullptr;
        }

        XrSwapchainCreateInfo private_info = state->create_info;
        private_info.next = nullptr;
        private_info.usageFlags |=
            XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        // A bridged D3D11 game's mipmapped swapchain (Cyberpunk 2077 asks for
        // four): the synthesizer writes mip 0 and takes single-mip outputs
        // only, and the bridge carries mip 0 only, so the private swapchains
        // have one. The direct D3D11 path never met this, because synthesis
        // wrote to the interop's own single-mip textures; a native D3D12
        // game keeps what it asked for.
        if (state->session->d3d11_bridge) {
            private_info.mipCount = 1;
        }
        XrResult refusal = XR_SUCCESS;
        if (!create_private_ring(
                state, private_info, kCurrentSlotCount, &current, &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::current_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private_ring(dispatch, &current);
            return nullptr;
        }
        if (!create_private_ring(
                state,
                private_info,
                async != nullptr ? async->synthetic_slots // DCS Control (0050)
                                 : synthetic_slot_count_for(*state->session),
                &synthetic,
                &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthetic_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private_ring(dispatch, &synthetic);
            destroy_private_ring(dispatch, &current);
            return nullptr;
        }

        auto synthesizer = std::make_shared<xrfg::D3D12FrameSynthesizer>();
        const SynthesisInitializeRecord initialize_record{
            state->create_info.width,
            state->create_info.height,
            current.d3d12_resources.size(),
            synthetic.d3d12_resources.size(),
            state->create_info.arraySize};
        // DCS Control (0038): under parallel_eye_synthesis, a queue of this
        // swapchain's own (the synthesizer holds it); null: the shared one.
        const Microsoft::WRL::ComPtr<ID3D12CommandQueue> own_queue =
            own_synthesis_queue(*state->session);
        const HRESULT gpu_result = initialize_synthesis_with_fallback(
            *state->session, initialize_record,
            [&](xrfg::D3D12OpticalFlowBackend backend) {
        return synthesizer->initialize(
            state->session->d3d12_device.Get(),
            own_queue ? own_queue.Get()
            : state->session->d3d12_synthesis_queue
                ? state->session->d3d12_synthesis_queue.Get()
                : state->session->d3d12_queue.Get(),
            history, // DCS Control (0050)
            std::span<ID3D12Resource* const>(
                current.d3d12_resources.data(),
                current.d3d12_resources.size()),
            std::span<ID3D12Resource* const>(
                synthetic.d3d12_resources.data(),
                synthetic.d3d12_resources.size()),
            static_cast<DXGI_FORMAT>(state->create_info.format),
            // These are the layer's own private swapchains, so the layer
            // picks the state they rest in. On a private synthesis queue
            // that has to be COMMON: D3D12 requires a non-simultaneous-
            // access texture to be in COMMON at the point queue ownership
            // transfers, and these transfer twice a pair - written by the
            // synthesis queue, read by the runtime against the queue the
            // application supplied. synchronize_consumer_queue orders the
            // two; it does not transfer ownership, and a fence alone leaves
            // what the reader sees undefined. Observed as synthetic frames
            // that were generated, paced and complete on time, and still
            // did not reach the headset: The Callisto Protocol under UEVR
            // held 45 with 1257 pairs, 99.6% of submissions on grid and the
            // synthetic marker flashing a few times a second rather than
            // forty-five.
            //
            // Resting in COMMON costs nothing. Every transition in the
            // synthesis lists already starts and ends at this state, and a
            // resource in COMMON is implicitly promoted on first use, so a
            // runtime that wants it as a render target still gets one.
            state->session->d3d12_synthesis_queue
                ? D3D12_RESOURCE_STATE_COMMON
                : D3D12_RESOURCE_STATE_RENDER_TARGET,
            backend,
            async != nullptr ? async->nvidia_options // DCS Control (0050)
                             : state->session->nvidia_options,
            synthesis_gpu_timing_wanted());
            }, async);
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthesis_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(gpu_result);
            }
            destroy_private_ring(dispatch, &synthetic);
            destroy_private_ring(dispatch, &current);
            return nullptr;
        }

        auto generation = std::make_shared<FrameGenerationSwapchainState>();
        adopt_current_ring(generation, current);
        adopt_synthetic_ring(generation, synthetic);
        generation->private_info = private_info; // DCS Control (0034)
        // DCS Control (0050): with `async`, set when the generation is taken
        // in. DCS Control (0057): 0038's optical-flow order (level 2) is gone.
        if (async == nullptr && state && state->session) {
            configure_smooth_cursor(*state->session, *synthesizer); // 0010
        }
        generation->synthesizer = std::move(synthesizer);
        if (failure_reason != nullptr) {
            *failure_reason = SwapchainEligibilityReason::ready;
        }
        return generation;
    } catch (...) {
        if (state && state->session && state->session->dispatch &&
            state->session->dispatch->destroy_swapchain != nullptr) {
            destroy_private_ring(state->session->dispatch, &synthetic);
            destroy_private_ring(state->session->dispatch, &current);
        }
        return nullptr;
    }
}

[[nodiscard]] std::shared_ptr<FrameGenerationSwapchainState>
create_d3d11_frame_generation_swapchains(
    const std::shared_ptr<SwapchainState>& state,
    std::span<ID3D11Texture2D* const> application_images,
    SwapchainEligibilityReason* failure_reason,
    std::uint64_t* failure_detail) {
    CreatedPrivateRing current;
    CreatedPrivateRing synthetic;
    if (failure_reason != nullptr) {
        *failure_reason = SwapchainEligibilityReason::exception;
    }
    if (failure_detail != nullptr) {
        *failure_detail = 0;
    }
    try {
        const auto& session = state->session;
        const auto& dispatch = session->dispatch;
        const bool is_color =
            (state->create_info.usageFlags &
             XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0;
        const bool is_depth =
            (state->create_info.usageFlags &
             XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
        const bool protected_content =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
        const bool static_image =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
        if (!is_color || is_depth || protected_content || static_image ||
            state->create_info.faceCount != 1 || application_images.empty() ||
            session->handle == XR_NULL_HANDLE ||
            dispatch->create_swapchain == nullptr ||
            dispatch->destroy_swapchain == nullptr ||
            dispatch->enumerate_swapchain_images == nullptr ||
            session->d3d11_device == nullptr ||
            session->d3d11_context == nullptr ||
            session->d3d12_device == nullptr ||
            session->d3d12_queue == nullptr) {
            if (failure_reason != nullptr) {
                *failure_reason = protected_content
                    ? SwapchainEligibilityReason::protected_content
                    : static_image
                        ? SwapchainEligibilityReason::static_image
                        : state->create_info.faceCount != 1
                            ? SwapchainEligibilityReason::unsupported_face_count
                            : SwapchainEligibilityReason::missing_dispatch_or_history;
            }
            return nullptr;
        }

        const auto destroy_private = [&]() noexcept {
            destroy_private_ring(dispatch, &synthetic);
            destroy_private_ring(dispatch, &current);
        };

        XrSwapchainCreateInfo private_info = state->create_info;
        private_info.next = nullptr;
        private_info.usageFlags |= XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                                   XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        XrResult refusal = XR_SUCCESS;
        if (!create_private_ring(
                state, private_info, kCurrentSlotCount, &current, &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::current_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private();
            return nullptr;
        }
        if (!create_private_ring(
                state,
                private_info,
                synthetic_slot_count_for(*session),
                &synthetic,
                &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthetic_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private();
            return nullptr;
        }

        auto interop =
            std::make_shared<xrfg::D3D11D3D12SwapchainInterop>();
        xrfg::D3D11InteropInitializationStage interop_failure_stage =
            xrfg::D3D11InteropInitializationStage::complete;
        HRESULT gpu_result = interop->initialize(
            session->d3d11_device.Get(),
            session->d3d11_context.Get(),
            session->d3d12_device.Get(),
            session->d3d12_queue.Get(),
            application_images,
            std::span<ID3D11Texture2D* const>(
                current.d3d11_resources.data(),
                current.d3d11_resources.size()),
            std::span<ID3D11Texture2D* const>(
                synthetic.d3d11_resources.data(),
                synthetic.d3d11_resources.size()),
            &interop_failure_stage);
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::d3d11_interop_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail =
                    (static_cast<std::uint64_t>(interop_failure_stage) << 32) |
                    static_cast<std::uint32_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        xrfg::D3D12HistoryInitializationStage history_failure_stage =
            xrfg::D3D12HistoryInitializationStage::complete;
        gpu_result = history->initialize(
            session->d3d12_device.Get(),
            session->d3d12_queue.Get(),
            interop->source_images(),
            D3D12_RESOURCE_STATE_COMMON,
            &history_failure_stage);
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::history_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail =
                    (static_cast<std::uint64_t>(history_failure_stage) << 32) |
                    static_cast<std::uint32_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto synthesizer = std::make_shared<xrfg::D3D12FrameSynthesizer>();
        const SynthesisInitializeRecord initialize_record{
            state->create_info.width,
            state->create_info.height,
            interop->current_destination_images().size(),
            interop->synthetic_destination_images().size(),
            state->create_info.arraySize};
        gpu_result = initialize_synthesis_with_fallback(
            *session, initialize_record,
            [&](xrfg::D3D12OpticalFlowBackend backend) {
                return synthesizer->initialize(
                    session->d3d12_device.Get(),
                    session->d3d12_queue.Get(),
                    history,
                    interop->current_destination_images(),
                    interop->synthetic_destination_images(),
                    static_cast<DXGI_FORMAT>(state->create_info.format),
                    D3D12_RESOURCE_STATE_COMMON,
                    backend,
                    session->nvidia_options,
                    synthesis_gpu_timing_wanted());
            });
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthesis_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto generation = std::make_shared<FrameGenerationSwapchainState>();
        adopt_current_ring(generation, current);
        adopt_synthetic_ring(generation, synthetic);
        generation->private_info = private_info; // DCS Control (0034)
        if (state && state->session) {
            configure_smooth_cursor(*state->session, *synthesizer); // 0010
        }
        generation->synthesizer = std::move(synthesizer);
        generation->interop = std::move(interop);
        {
            std::scoped_lock lock(state->mutex);
            state->d3d12_history = std::move(history);
        }
        if (failure_reason != nullptr) {
            *failure_reason = SwapchainEligibilityReason::ready;
        }
        return generation;
    } catch (...) {
        if (state && state->session && state->session->dispatch &&
            state->session->dispatch->destroy_swapchain != nullptr) {
            destroy_private_ring(state->session->dispatch, &synthetic);
            destroy_private_ring(state->session->dispatch, &current);
        }
        return nullptr;
    }
}

// A refused private swapchain is the only failure that says anything about the
// rest of the session: whatever ceiling the runtime reached, the application's
// own creations are competing for it. Synthesis, interop and an unusable image
// are local to the one swapchain that hit them.
[[nodiscard]] bool budget_refusal(SwapchainEligibilityReason reason) noexcept {
    return reason ==
               SwapchainEligibilityReason::current_private_swapchain_failed ||
           reason ==
               SwapchainEligibilityReason::synthetic_private_swapchain_failed;
}

// Hands every private swapchain in the session back to the runtime.
//
// The caller must own the frame call mutex and, when a presenter is running,
// have drained it and taken the content lock first: a queued submission names
// these swapchains, and destroying one the runtime still has queued latches a
// presenter failure for the rest of the session.
void release_session_generation_budget(
    const std::shared_ptr<SessionState>& session) noexcept {
    try {
        if (!session) {
            return;
        }
        {
            // The retained repeat names private swapchains of its own.
            std::scoped_lock lock(session->presenter_mutex);
            session->presenter_last_frame.reset();
            session->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        }
        for (const auto& swapchain : find_swapchains(session)) {
            std::scoped_lock call_lock(swapchain->call_mutex);
            swapchain->generation_eligible_pending = false;
            swapchain->generation_declined = true;
            drain_swapchain_gpu(swapchain);
            destroy_frame_generation_swapchains(swapchain);
            release_swapchain_history(swapchain); // DCS VR Control (0006)
        }
    } catch (...) {
    }
}

// Creates the generation resources a swapchain deferred at enumeration time.
// Returns false only when the runtime refused a private swapchain, which is
// the caller's signal to hand the session's whole budget back.
[[nodiscard]] std::shared_ptr<FrameGenerationSwapchainState>
create_vulkan_frame_generation_swapchains(
    const std::shared_ptr<SwapchainState>& state,
    std::span<const VkImage> application_images,
    SwapchainEligibilityReason* failure_reason,
    std::uint64_t* failure_detail) {
    CreatedPrivateRing current;
    CreatedPrivateRing synthetic;
    if (failure_reason != nullptr) {
        *failure_reason = SwapchainEligibilityReason::exception;
    }
    if (failure_detail != nullptr) {
        *failure_detail = 0;
    }
    try {
        const auto& session = state->session;
        const auto& dispatch = session->dispatch;
        const bool is_color =
            (state->create_info.usageFlags &
             XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0;
        const bool is_depth =
            (state->create_info.usageFlags &
             XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
        const bool protected_content =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
        const bool static_image =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
        // In a Vulkan session the swapchain format is a VkFormat; the
        // synthesizer works in the D3D12 format the shared textures take.
        const auto vulkan_format =
            static_cast<VkFormat>(state->create_info.format);
        const DXGI_FORMAT dxgi_format =
            xrfg::dxgi_format_for_vulkan(vulkan_format);
        // A Vulkan application need not render into the swapchain image:
        // OpenComposite copies the game's own texture in, so No Man's Sky's
        // swapchains carry only TRANSFER_DST. Any non-depth swapchain is a
        // colour one here; the layer's private rings add the attachment bit
        // for themselves.
        static_cast<void>(is_color);
        if (is_depth || protected_content || static_image ||
            state->create_info.faceCount != 1 || application_images.empty() ||
            session->handle == XR_NULL_HANDLE ||
            dispatch->create_swapchain == nullptr ||
            dispatch->destroy_swapchain == nullptr ||
            dispatch->enumerate_swapchain_images == nullptr ||
            session->vulkan_binding.device == VK_NULL_HANDLE ||
            session->d3d12_device == nullptr ||
            session->d3d12_queue == nullptr ||
            dxgi_format == DXGI_FORMAT_UNKNOWN) {
            if (failure_reason != nullptr) {
                *failure_reason = protected_content
                    ? SwapchainEligibilityReason::protected_content
                    : static_image
                        ? SwapchainEligibilityReason::static_image
                        : state->create_info.faceCount != 1
                            ? SwapchainEligibilityReason::unsupported_face_count
                            : dxgi_format == DXGI_FORMAT_UNKNOWN
                                ? SwapchainEligibilityReason::unsupported_vulkan_format
                                : SwapchainEligibilityReason::missing_dispatch_or_history;
            }
            if (failure_detail != nullptr && dxgi_format == DXGI_FORMAT_UNKNOWN) {
                *failure_detail = static_cast<std::uint64_t>(state->create_info.format);
            }
            return nullptr;
        }

        const auto destroy_private = [&]() noexcept {
            destroy_private_ring(dispatch, &synthetic);
            destroy_private_ring(dispatch, &current);
        };

        XrSwapchainCreateInfo private_info = state->create_info;
        private_info.next = nullptr;
        private_info.usageFlags |= XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                                   XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        XrResult refusal = XR_SUCCESS;
        if (!create_private_ring(
                state, private_info, kCurrentSlotCount, &current, &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::current_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private();
            return nullptr;
        }
        if (!create_private_ring(
                state,
                private_info,
                synthetic_slot_count_for(*session),
                &synthetic,
                &refusal)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthetic_private_swapchain_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(refusal));
            }
            destroy_private();
            return nullptr;
        }

        // Vulkan cannot describe an image after the fact; the create info
        // the application's swapchain was made with is the description, and
        // the private swapchains were made from the same one.
        xrfg::VulkanImageDescription description{};
        description.format = vulkan_format;
        description.width = state->create_info.width;
        description.height = state->create_info.height;
        description.array_size = state->create_info.arraySize;
        description.mip_levels = state->create_info.mipCount;
        description.sample_count = state->create_info.sampleCount;
        auto interop = std::make_shared<xrfg::VulkanD3D12SwapchainInterop>();
        xrfg::VulkanInteropInitializationStage interop_failure_stage =
            xrfg::VulkanInteropInitializationStage::complete;
        HRESULT gpu_result = interop->initialize(
            session->vulkan_binding,
            session->d3d12_device.Get(),
            session->d3d12_queue.Get(),
            description,
            application_images,
            std::span<const VkImage>(
                current.vulkan_resources.data(),
                current.vulkan_resources.size()),
            std::span<const VkImage>(
                synthetic.vulkan_resources.data(),
                synthetic.vulkan_resources.size()),
            &interop_failure_stage);
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::vulkan_interop_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail =
                    (static_cast<std::uint64_t>(interop_failure_stage) << 32) |
                    static_cast<std::uint32_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        xrfg::D3D12HistoryInitializationStage history_failure_stage =
            xrfg::D3D12HistoryInitializationStage::complete;
        gpu_result = history->initialize(
            session->d3d12_device.Get(),
            session->d3d12_queue.Get(),
            interop->source_images(),
            D3D12_RESOURCE_STATE_COMMON,
            &history_failure_stage);
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::history_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail =
                    (static_cast<std::uint64_t>(history_failure_stage) << 32) |
                    static_cast<std::uint32_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto synthesizer = std::make_shared<xrfg::D3D12FrameSynthesizer>();
        const SynthesisInitializeRecord initialize_record{
            state->create_info.width,
            state->create_info.height,
            interop->current_destination_images().size(),
            interop->synthetic_destination_images().size(),
            state->create_info.arraySize};
        gpu_result = initialize_synthesis_with_fallback(
            *session, initialize_record,
            [&](xrfg::D3D12OpticalFlowBackend backend) {
                return synthesizer->initialize(
                    session->d3d12_device.Get(),
                    session->d3d12_queue.Get(),
                    history,
                    interop->current_destination_images(),
                    interop->synthetic_destination_images(),
                    dxgi_format,
                    D3D12_RESOURCE_STATE_COMMON,
                    backend,
                    session->nvidia_options,
                    synthesis_gpu_timing_wanted());
            });
        if (FAILED(gpu_result)) {
            if (failure_reason != nullptr) {
                *failure_reason =
                    SwapchainEligibilityReason::synthesis_initialize_failed;
            }
            if (failure_detail != nullptr) {
                *failure_detail = static_cast<std::uint64_t>(gpu_result);
            }
            destroy_private();
            return nullptr;
        }

        auto generation = std::make_shared<FrameGenerationSwapchainState>();
        adopt_current_ring(generation, current);
        adopt_synthetic_ring(generation, synthetic);
        generation->private_info = private_info; // DCS Control (0034)
        if (state && state->session) {
            configure_smooth_cursor(*state->session, *synthesizer); // 0010
        }
        generation->synthesizer = std::move(synthesizer);
        generation->interop = std::move(interop);
        {
            std::scoped_lock lock(state->mutex);
            state->d3d12_history = std::move(history);
        }
        if (failure_reason != nullptr) {
            *failure_reason = SwapchainEligibilityReason::ready;
        }
        return generation;
    } catch (...) {
        if (state && state->session && state->session->dispatch) {
            destroy_private_ring(state->session->dispatch, &synthetic);
            destroy_private_ring(state->session->dispatch, &current);
        }
        return nullptr;
    }
}

// DCS Control (0050): a slow_step record (see bridge_flight_logger.hpp): the
// step's time since `started`, written when it reached `minimum_ms`.
void log_slow_step(
    std::int64_t result,
    std::chrono::steady_clock::time_point started,
    std::uint64_t handle,
    std::uint64_t outcome,
    std::int64_t minimum_ms = 0) noexcept {
    const std::int64_t took_us = std::max<std::int64_t>(
        0,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count());
    if (took_us < minimum_ms * 1000) {
        return;
    }
    xrfg::bridge_flight_logger().timed_event(
        xrfg::BridgeFlightOperation::slow_step,
        result,
        static_cast<std::uint64_t>(took_us),
        static_cast<std::uint64_t>(took_us / 1000),
        handle,
        outcome);
}

// DCS Control (0050): frame generation armed on a thread of its own (`[ofxr]
// async_arm`); see ensure_frame_generation. Defined below.
[[nodiscard]] std::optional<bool> arm_frame_generation_async(
    const std::shared_ptr<SwapchainState>& state) noexcept;

[[nodiscard]] bool ensure_frame_generation(
    const std::shared_ptr<SwapchainState>& state) noexcept {
    try {
        if (!state || !state->session) {
            return true;
        }
        std::scoped_lock call_lock(state->call_mutex);
        if (!state->generation_eligible_pending || state->generation_declined) {
            return true;
        }
        {
            std::scoped_lock lock(state->mutex);
            if (state->frame_generation) {
                state->generation_eligible_pending = false;
                return true;
            }
        }
        // DCS Control (0050): `[ofxr] async_arm`: on a thread of its own,
        // the frames passing through until it is taken in; on here as before
        // where it does not apply or the thread failed.
        if (const std::optional<bool> async = arm_frame_generation_async(state)) {
            return *async;
        }
        // DCS Control (0050): timed (slow_step result=1).
        const auto arm_started = std::chrono::steady_clock::now();
        const std::uint64_t auxiliary =
            (static_cast<std::uint64_t>(state->enumerated_image_count) << 32) |
            state->create_info.arraySize;
        SwapchainEligibilityReason reason =
            SwapchainEligibilityReason::exception;
        std::uint64_t detail = 0;
        // Enumeration ran before the application had submitted anything, so
        // nothing else was touching the queue. This runs on the frame path,
        // where a release on another thread may be capturing into history and
        // synthesizer initialisation submits work of its own.
        std::shared_ptr<FrameGenerationSwapchainState> candidate;
        {
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            if (state->session->graphics_binding ==
                SessionGraphicsBinding::d3d11) {
                // Ask the runtime for the images again rather than holding a
                // reference to each of them from enumeration until whenever
                // the application first composites with this swapchain. Those
                // are the application's textures: keeping them alive here
                // outlives what the layer is entitled to hold, and an
                // application that exits without destroying its swapchains
                // then releases them during teardown, which hung the D3D11
                // call chain tests at process exit. xrEnumerateSwapchainImages
                // may be called as often as we like.
                std::vector<XrSwapchainImageD3D11KHR> enumerated(
                    state->enumerated_image_count,
                    XrSwapchainImageD3D11KHR{
                        XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR, nullptr, nullptr});
                std::uint32_t count = 0;
                const XrResult enumerate_result =
                    state->session->dispatch->enumerate_swapchain_images(
                        state->handle,
                        state->enumerated_image_count,
                        &count,
                        reinterpret_cast<XrSwapchainImageBaseHeader*>(
                            enumerated.data()));
                std::vector<ID3D11Texture2D*> images;
                if (XR_SUCCEEDED(enumerate_result) &&
                    count == state->enumerated_image_count) {
                    images.reserve(count);
                    for (const XrSwapchainImageD3D11KHR& image : enumerated) {
                        images.push_back(image.texture);
                    }
                }
                if (images.empty()) {
                    reason = SwapchainEligibilityReason::invalid_d3d11_image;
                    detail = static_cast<std::uint64_t>(
                        static_cast<std::int64_t>(enumerate_result));
                } else {
                    candidate = create_d3d11_frame_generation_swapchains(
                        state,
                        std::span<ID3D11Texture2D* const>(
                            images.data(), images.size()),
                        &reason,
                        &detail);
                }
            } else if (state->session->graphics_binding ==
                       SessionGraphicsBinding::vulkan) {
                // Re-enumerated for the same reason as D3D11's above: the
                // images are the application's.
                std::vector<XrSwapchainImageVulkanKHR> enumerated(
                    state->enumerated_image_count,
                    XrSwapchainImageVulkanKHR{
                        XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR, nullptr,
                        VK_NULL_HANDLE});
                std::uint32_t count = 0;
                const XrResult enumerate_result =
                    state->session->dispatch->enumerate_swapchain_images(
                        state->handle,
                        state->enumerated_image_count,
                        &count,
                        reinterpret_cast<XrSwapchainImageBaseHeader*>(
                            enumerated.data()));
                std::vector<VkImage> images;
                if (XR_SUCCEEDED(enumerate_result) &&
                    count == state->enumerated_image_count) {
                    images.reserve(count);
                    for (const XrSwapchainImageVulkanKHR& image : enumerated) {
                        if (image.image != VK_NULL_HANDLE) {
                            images.push_back(image.image);
                        }
                    }
                }
                if (images.size() != state->enumerated_image_count) {
                    images.clear();
                }
                if (images.empty()) {
                    reason = SwapchainEligibilityReason::invalid_vulkan_image;
                    detail = static_cast<std::uint64_t>(
                        static_cast<std::int64_t>(enumerate_result));
                } else {
                    candidate = create_vulkan_frame_generation_swapchains(
                        state,
                        std::span<const VkImage>(images.data(), images.size()),
                        &reason,
                        &detail);
                }
            } else {
                candidate = create_d3d12_frame_generation_swapchains(
                    state, &reason, &detail);
            }
        }
        if (!candidate) {
            state->generation_declined = true;
            log_swapchain_eligibility(state, reason, detail, auxiliary);
            // DCS VR Control (0006): nothing will capture into it now.
            release_swapchain_history(state);
            log_slow_step(1, arm_started, handle_value(state->handle), 1); // 0050
            return !budget_refusal(reason);
        }
        {
            std::scoped_lock lock(state->mutex);
            state->frame_generation = std::move(candidate);
        }
        state->generation_eligible_pending = false;
        log_swapchain_eligibility(
            state,
            SwapchainEligibilityReason::ready,
            state->enumerated_image_count,
            auxiliary);
        log_slow_step(1, arm_started, handle_value(state->handle), 0); // 0050
        return true;
    } catch (...) {
        return true;
    }
}

// DCS Control (0050): `[ofxr] async_arm`. Arming a swapchain - its private
// swapchains (the runtime's xrCreateSwapchain, tens of milliseconds each),
// its history and its synthesizer (pipelines, the optical-flow session) -
// held the application's xrEndFrame for 55-136 ms right after DCS left its
// F10 map. With the key it runs on a thread of its own, as 0034's second
// synthetic slot does, and the frames pass through until a later xrEndFrame
// takes the generation in (arm_frame_generation_async).
//
// Why it is safe off the frame path: the thread takes none of the layer's
// locks but the swapchain's `mutex`, briefly (the history reads the
// enumerated images and the bridge), so it can be joined from anywhere that
// does not hold that one. It calls the runtime as 0034's thread does
// (xrCreateSwapchain and xrEnumerateSwapchainImages on private swapchains
// nothing else names yet). On the device it only creates objects - the
// history's and the synthesizer's resources, pipelines, fences and its
// optical-flow session - which D3D12 allows from any thread; nothing it does
// queues GPU work (the smooth cursor's upload is set when the generation is
// taken in, under gpu_mutex, as everything else
// that queues work), so no queue sees work from it. What it reads of the
// session's that the frame path may change - the backend, the optical-flow
// options, the synthetic ring's size - is taken when it starts; a fallback
// to FidelityFX and a change of options meanwhile are applied when the
// generation is taken in. The history it makes is published only then, so no
// capture runs into it before. Its result is never used once the swapchain
// is torn down: destroy_frame_generation_swapchains (every swapchain and
// session teardown, and the deeper pipeline's fallback) and the embedded
// control's own arming retire it first: join, then destroy what it made.
struct AsyncArmState {
    std::mutex mutex;
    std::thread worker;
    bool done{};
    AsyncArmInputs inputs;
    std::shared_ptr<FrameGenerationSwapchainState> generation;
    SwapchainEligibilityReason reason{SwapchainEligibilityReason::exception};
    std::uint64_t detail{};
    std::chrono::steady_clock::time_point started_at{};
    std::chrono::steady_clock::time_point finished_at{};

    AsyncArmState() = default;
    AsyncArmState(const AsyncArmState&) = delete;
    AsyncArmState& operator=(const AsyncArmState&) = delete;
    // Normally joined (retire_async_arm, or the frame that takes it in).
    // Otherwise (the last reference may be the thread's own) never joined
    // from here, as LazySyntheticSlot.
    ~AsyncArmState() {
        if (worker.joinable()) {
            worker.detach();
        }
    }
};

// A generation the arming thread made that no frame took in: its private
// swapchains go back to the runtime. Nothing ever acquired them, and the
// synthesizer queued no GPU work.
void discard_async_generation(
    const std::shared_ptr<SessionState>& session,
    const std::shared_ptr<FrameGenerationSwapchainState>& generation) noexcept {
    try {
        if (!generation || !session || !session->dispatch ||
            session->dispatch->destroy_swapchain == nullptr) {
            return;
        }
        for (PrivateSwapchainState& image : generation->synthetic) {
            if (image.handle != XR_NULL_HANDLE) {
                static_cast<void>(session->dispatch->destroy_swapchain(image.handle));
                image.handle = XR_NULL_HANDLE;
            }
        }
        for (PrivateSwapchainState& image : generation->current) {
            if (image.handle != XR_NULL_HANDLE) {
                static_cast<void>(session->dispatch->destroy_swapchain(image.handle));
                image.handle = XR_NULL_HANDLE;
            }
        }
        generation->synthesizer.reset();
    } catch (...) {
    }
}

// Joins `arm`'s thread, unless it is this one.
void join_async_arm(AsyncArmState& arm) noexcept {
    try {
        std::thread worker;
        {
            std::scoped_lock lock(arm.mutex);
            worker = std::move(arm.worker);
        }
        if (worker.joinable()) {
            if (worker.get_id() == std::this_thread::get_id()) {
                worker.detach();
            } else {
                worker.join();
            }
        }
    } catch (...) {
    }
}

void retire_async_arm(const std::shared_ptr<SwapchainState>& state) noexcept {
    try {
        if (!state) {
            return;
        }
        std::shared_ptr<AsyncArmState> arm;
        {
            std::scoped_lock lock(state->mutex);
            arm = std::move(state->async_arm);
        }
        if (!arm) {
            return;
        }
        join_async_arm(*arm);
        std::shared_ptr<FrameGenerationSwapchainState> generation;
        {
            std::scoped_lock lock(arm->mutex);
            generation = std::move(arm->generation);
            arm->inputs.history.reset();
        }
        discard_async_generation(state->session, generation);
    } catch (...) {
    }
}

// Under `[ofxr] async_arm`, on a D3D12 session (the D3D11 bridge's included):
// starts arming `state` on a thread of its own, or takes in what that thread
// made. The swapchain's call_mutex is held (ensure_frame_generation).
// nullopt: arm on the frame path as before (the key is off, another binding,
// or the thread failed - the frame path then also handles a budget refusal
// as it always has). true: arming is under way (the frame passes through) or
// the generation was taken in.
[[nodiscard]] std::optional<bool> arm_frame_generation_async(
    const std::shared_ptr<SwapchainState>& state) noexcept {
    try {
        const std::shared_ptr<SessionState>& session = state->session;
        if (!session->async_arm ||
            session->graphics_binding != SessionGraphicsBinding::d3d12 ||
            state->async_arm_failed) {
            return std::nullopt;
        }
        std::shared_ptr<AsyncArmState> arm;
        {
            std::scoped_lock lock(state->mutex);
            arm = state->async_arm;
        }
        if (!arm) {
            arm = std::make_shared<AsyncArmState>();
            // Taken here, on the thread that changes them.
            arm->inputs.backend = session->optical_flow_backend;
            if (arm->inputs.backend == xrfg::D3D12OpticalFlowBackend::nvidia &&
                session->nvidia_backend_unavailable) {
                arm->inputs.backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
            }
            arm->inputs.nvidia_options = session->nvidia_options;
            arm->inputs.synthetic_slots = synthetic_slot_count_for(*session);
            arm->started_at = std::chrono::steady_clock::now();
            {
                std::scoped_lock lock(state->mutex);
                state->async_arm = arm;
            }
            try {
                std::scoped_lock arm_lock(arm->mutex);
                arm->worker = std::thread([state, arm]() noexcept {
                    AsyncArmInputs inputs;
                    {
                        std::scoped_lock lock(arm->mutex);
                        inputs = arm->inputs;
                    }
                    SwapchainEligibilityReason reason =
                        SwapchainEligibilityReason::exception;
                    std::uint64_t detail = 0;
                    std::shared_ptr<FrameGenerationSwapchainState> generation;
                    try {
                        generation = create_d3d12_frame_generation_swapchains(
                            state, &reason, &detail, &inputs);
                    } catch (...) {
                        generation.reset();
                    }
                    try {
                        std::scoped_lock lock(arm->mutex);
                        arm->inputs = std::move(inputs);
                        arm->generation = std::move(generation);
                        arm->reason = reason;
                        arm->detail = detail;
                        arm->finished_at = std::chrono::steady_clock::now();
                        arm->done = true;
                    } catch (...) {
                    }
                });
            } catch (...) {
                // No thread: armed on the frame path instead.
                {
                    std::scoped_lock lock(state->mutex);
                    state->async_arm.reset();
                }
                state->async_arm_failed = true;
                return std::nullopt;
            }
            log_slow_step(1, arm->started_at, handle_value(state->handle), 2);
            return true;
        }
        {
            std::scoped_lock lock(arm->mutex);
            if (!arm->done) {
                return true;
            }
        }
        join_async_arm(*arm);
        {
            std::scoped_lock lock(state->mutex);
            if (state->async_arm == arm) {
                state->async_arm.reset();
            }
        }
        std::shared_ptr<FrameGenerationSwapchainState> generation;
        AsyncArmInputs inputs;
        SwapchainEligibilityReason reason{};
        std::uint64_t detail = 0;
        std::chrono::steady_clock::duration took{};
        {
            std::scoped_lock lock(arm->mutex);
            generation = std::move(arm->generation);
            inputs = std::move(arm->inputs);
            reason = arm->reason;
            detail = arm->detail;
            took = arm->finished_at - arm->started_at;
        }
        const auto log_taken = [&](std::uint64_t outcome) {
            const std::int64_t took_us = std::max<std::int64_t>(
                0, std::chrono::duration_cast<std::chrono::microseconds>(took).count());
            xrfg::bridge_flight_logger().timed_event(
                xrfg::BridgeFlightOperation::slow_step,
                5,
                static_cast<std::uint64_t>(took_us),
                static_cast<std::uint64_t>(took_us / 1000),
                handle_value(state->handle),
                outcome);
        };
        if (!generation || !generation->synthesizer) {
            // Armed on the frame path now, as before: the same attempt, and a
            // budget refusal handled where it always was.
            log_swapchain_eligibility(state, reason, detail, 0);
            log_taken(1);
            state->async_arm_failed = true;
            return std::nullopt;
        }
        // A history made by the thread is the one its synthesizer reads; one
        // published meanwhile by another path would leave captures going
        // elsewhere (no path does while the thread runs, but never mixed).
        bool taken = true;
        if (inputs.history_new) {
            std::scoped_lock lock(state->mutex);
            taken = !state->d3d12_history;
        }
        if (taken) {
            std::scoped_lock gpu_lock(session->gpu_mutex);
            if (inputs.nvidia_fell_back) {
                // As initialize_synthesis_with_fallback does on the frame path.
                session->nvidia_backend_unavailable = true;
                session->optical_flow_backend =
                    xrfg::D3D12OpticalFlowBackend::fidelity_fx;
            }
            // The menu changed the optical flow meanwhile: as the embedded
            // control does to a generation it already has.
            const xrfg::D3D12OpticalFlowBackend made_with = inputs.nvidia_fell_back
                ? xrfg::D3D12OpticalFlowBackend::fidelity_fx
                : inputs.backend;
            xrfg::D3D12OpticalFlowBackend wanted = session->optical_flow_backend;
            if (wanted == xrfg::D3D12OpticalFlowBackend::nvidia &&
                session->nvidia_backend_unavailable) {
                wanted = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
            }
            if (wanted != made_with ||
                inputs.nvidia_options.preset != session->nvidia_options.preset ||
                inputs.nvidia_options.input_scale != session->nvidia_options.input_scale ||
                inputs.nvidia_options.bidirectional !=
                    session->nvidia_options.bidirectional ||
                // DCS Control (0066): and the live one.
                inputs.nvidia_options.occlusion_aware !=
                    session->nvidia_options.occlusion_aware) {
                taken = SUCCEEDED(generation->synthesizer->reconfigure(
                    wanted, session->nvidia_options));
            }
            if (taken) {
                configure_smooth_cursor(*session, *generation->synthesizer); // 0010
            }
        }
        if (!taken) {
            discard_async_generation(session, generation);
            log_taken(2);
            state->async_arm_failed = true;
            return std::nullopt;
        }
        {
            std::scoped_lock lock(state->mutex);
            if (inputs.history_new) {
                state->d3d12_history = std::move(inputs.history);
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
            }
            state->frame_generation = std::move(generation);
        }
        state->generation_eligible_pending = false;
        log_swapchain_eligibility(
            state,
            SwapchainEligibilityReason::ready,
            state->enumerated_image_count,
            (static_cast<std::uint64_t>(state->enumerated_image_count) << 32) |
                state->create_info.arraySize);
        log_taken(0);
        return true;
    } catch (...) {
        return std::nullopt;
    }
}

// The deeper pipeline costs four private swapchains per application
// swapchain against the shallow one's three, and a runtime caps the session:
// SteamVR at 16. Ghostwire Tokyo under UEVR with depth submission creates
// eight of its own, so the second eye's synthetic ring was the sixteenth and
// SteamVR refused it, which latched the budget and passed the whole session
// through. Nothing has been generated when arming fails, so the depth is
// still free to change: every private ring made so far is released, the
// session drops to the shallow depth, and arming runs once more. Only
// without a presenter, which would hold submissions naming those rings.
// 3X costs the same four and falls back the same way, to one synthetic.
[[nodiscard]] bool fall_back_to_shallow_pipeline(
    const std::shared_ptr<SessionState>& session,
    const std::shared_ptr<SwapchainState>& refused,
    std::span<const ProjectionResourceMapping> mappings) noexcept {
    try {
        if (!session ||
            (!session->deep_pipeline &&
             session->frames_per_application_frame <= 2) ||
            continuous_presenter_active(session)) {
            return false;
        }
        log_swapchain_eligibility(
            refused,
            SwapchainEligibilityReason::deep_pipeline_fallback,
            0,
            handle_value(session->handle));
        for (const auto& swapchain : find_swapchains(session)) {
            drain_swapchain_gpu(swapchain);
            destroy_frame_generation_swapchains(swapchain);
            std::scoped_lock call_lock(swapchain->call_mutex);
            std::scoped_lock lock(swapchain->mutex);
            // The next capture is a new ring's first; a serial from the old
            // one would only refuse the pair.
            swapchain->last_released_capture.reset();
            swapchain->last_released_motion_vectors.reset();
        }
        session->deep_pipeline = false;
        session->frames_per_application_frame = 2;
        session->two_slot_synthetic_ring = false;
        if (session->triple_switchable) {
            session->fixed_frame_multiplier.hold();
        }
        session->triple_switchable = false;
        // Adaptive needs the ring this just gave up.
        // DCS Control (0032): and so does adaptive cadence (its frames of 3).
        if (session->cadence_running.exchange(false)) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::adaptive_switch,
                static_cast<std::int64_t>(xrfg::latency::AdaptiveReason::cadence),
                2,
                0,
                0);
        }
        if (session->adaptive_active.exchange(false)) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::adaptive_switch,
                static_cast<std::int64_t>(xrfg::latency::AdaptiveReason::enabled),
                2,
                0,
                0);
        }
        for (const ProjectionResourceMapping& mapping : mappings) {
            const auto swapchain = find_swapchain(mapping.application_swapchain);
            if (!swapchain) {
                continue;
            }
            std::scoped_lock call_lock(swapchain->call_mutex);
            swapchain->generation_declined = false;
            swapchain->generation_eligible_pending = true;
        }
        return true;
    } catch (...) {
        return false;
    }
}

// Spends the generation budget on the swapchains this frame actually submits
// as projection views. Returns false once the runtime has refused one, meaning
// the caller must release the session's budget and stop generating.
[[nodiscard]] bool ensure_projection_frame_generation(
    const std::shared_ptr<SessionState>& session,
    std::span<const ProjectionResourceMapping> mappings) noexcept {
    if (!session ||
        session->generation_budget_exhausted.load(std::memory_order_acquire)) {
        return true;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        bool refused = false;
        for (const ProjectionResourceMapping& mapping : mappings) {
            const auto swapchain = find_swapchain(mapping.application_swapchain);
            if (!swapchain || ensure_frame_generation(swapchain)) {
                continue;
            }
            if (attempt == 0 &&
                fall_back_to_shallow_pipeline(session, swapchain, mappings)) {
                refused = true;
                break;
            }
            session->generation_budget_exhausted.store(
                true, std::memory_order_release);
            log_swapchain_eligibility(
                swapchain,
                SwapchainEligibilityReason::budget_exhausted,
                0,
                handle_value(session->handle));
            return false;
        }
        if (!refused) {
            return true;
        }
    }
    return true;
}

// Whether any swapchain this frame submits as a projection view still owes the
// work ensure_projection_frame_generation would do. Cheap: two locks per
// mapping and no allocation, and it answers true at most once per swapchain
// for the life of a session.
[[nodiscard]] bool projection_frame_generation_pending(
    const std::shared_ptr<SessionState>& session,
    std::span<const ProjectionResourceMapping> mappings) noexcept {
    try {
        if (!session || session->generation_budget_exhausted.load(
                            std::memory_order_acquire)) {
            return false;
        }
        for (const ProjectionResourceMapping& mapping : mappings) {
            const auto swapchain = find_swapchain(mapping.application_swapchain);
            if (!swapchain) {
                continue;
            }
            std::scoped_lock call_lock(swapchain->call_mutex);
            if (swapchain->generation_eligible_pending &&
                !swapchain->generation_declined) {
                return true;
            }
        }
        return false;
    } catch (...) {
        return false;
    }
}

template <typename Function>
[[nodiscard]] bool load_function(
    PFN_xrGetInstanceProcAddr get_instance_proc_addr,
    XrInstance instance,
    const char* name,
    Function& output) {
    PFN_xrVoidFunction function = nullptr;
    const XrResult result = get_instance_proc_addr(instance, name, &function);
    if (XR_FAILED(result) || function == nullptr) {
        output = nullptr;
        return false;
    }
    output = reinterpret_cast<Function>(function);
    return true;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_instance_proc_addr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function);
XRAPI_ATTR XrResult XRAPI_CALL layer_create_api_layer_instance(
    const XrInstanceCreateInfo* create_info,
    const XrApiLayerCreateInfo* layer_info,
    XrInstance* instance);
XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_instance(XrInstance instance);
XRAPI_ATTR XrResult XRAPI_CALL layer_create_session(
    XrInstance instance,
    const XrSessionCreateInfo* create_info,
    XrSession* session);
XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_session(XrSession session);
XRAPI_ATTR XrResult XRAPI_CALL layer_begin_session(
    XrSession session,
    const XrSessionBeginInfo* begin_info);
XRAPI_ATTR XrResult XRAPI_CALL layer_end_session(XrSession session);
XRAPI_ATTR XrResult XRAPI_CALL layer_wait_frame(
    XrSession session,
    const XrFrameWaitInfo* wait_info,
    XrFrameState* frame_state);
XRAPI_ATTR XrResult XRAPI_CALL layer_begin_frame(
    XrSession session,
    const XrFrameBeginInfo* begin_info);
XRAPI_ATTR XrResult XRAPI_CALL layer_end_frame(
    XrSession session,
    const XrFrameEndInfo* end_info);
XRAPI_ATTR XrResult XRAPI_CALL layer_create_swapchain(
    XrSession session,
    const XrSwapchainCreateInfo* create_info,
    XrSwapchain* swapchain);
XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_swapchain(XrSwapchain swapchain);
XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_space(XrSpace space);
// The runtime's list with the sharing extensions a D3D12 interop needs added
// where it lacks them. SteamVR asks for external memory and timeline
// semaphores but not for exporting a semaphore to D3D12, so a list from it
// gains VK_KHR_external_semaphore_win32 (device) and
// VK_KHR_external_semaphore_capabilities (instance). Every Windows driver
// that implements external memory implements these too.
[[nodiscard]] std::string augment_vulkan_extension_list(
    std::string_view list,
    bool device_list,
    std::uint64_t* appended_bits) {
    std::string augmented(list);
    const VulkanExtensionSummary present =
        summarize_vulkan_extension_string(list);
    const auto append = [&](std::string_view name) {
        const std::uint64_t bit = vulkan_interop_extension_bit(name);
        if ((present.bits & bit) != 0) {
            return;
        }
        if (!augmented.empty()) {
            augmented.push_back(' ');
        }
        augmented.append(name);
        *appended_bits |= bit;
    };
    if (device_list) {
        append("VK_KHR_external_semaphore_win32");
    } else {
        append("VK_KHR_external_semaphore_capabilities");
    }
    return augmented;
}

XrResult get_vulkan_extensions_recorded(
    PFN_GetVulkanExtensions next,
    std::int64_t selector,
    XrInstance instance,
    XrSystemId system_id,
    std::uint32_t capacity,
    std::uint32_t* count,
    char* buffer) {
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    if (count == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    // Read the runtime's whole list whatever the application asked for, so
    // the size query and the fill call both answer for the augmented list.
    std::uint32_t runtime_count = 0;
    XrResult result = next(instance, system_id, 0, &runtime_count, nullptr);
    if (XR_FAILED(result) || runtime_count == 0) {
        return next(instance, system_id, capacity, count, buffer);
    }
    std::string runtime_list(runtime_count, '\0');
    result = next(
        instance, system_id, runtime_count, &runtime_count, runtime_list.data());
    if (XR_FAILED(result)) {
        return next(instance, system_id, capacity, count, buffer);
    }
    runtime_list.resize(runtime_count > 0 ? runtime_count - 1 : 0);
    std::uint64_t appended_bits = 0;
    const std::string augmented = augment_vulkan_extension_list(
        runtime_list, selector == 3, &appended_bits);
    *count = static_cast<std::uint32_t>(augmented.size() + 1);
    if (capacity == 0) {
        return XR_SUCCESS;
    }
    if (buffer == nullptr || capacity < *count) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }
    std::memcpy(buffer, augmented.c_str(), augmented.size() + 1);
    // Only the call that fills the buffer is recorded; the size query before
    // it would record the same list twice.
    const VulkanExtensionSummary summary =
        summarize_vulkan_extension_string(runtime_list);
    log_vulkan_negotiation(
        selector, summary.count, summary.bits, runtime_list.size());
    log_vulkan_negotiation(10, static_cast<std::uint64_t>(selector), appended_bits);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_instance_extensions(
    XrInstance instance,
    XrSystemId system_id,
    std::uint32_t capacity,
    std::uint32_t* count,
    char* buffer) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        return get_vulkan_extensions_recorded(
            dispatch ? dispatch->vulkan.get_instance_extensions : nullptr,
            2, instance, system_id, capacity, count, buffer);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_device_extensions(
    XrInstance instance,
    XrSystemId system_id,
    std::uint32_t capacity,
    std::uint32_t* count,
    char* buffer) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        return get_vulkan_extensions_recorded(
            dispatch ? dispatch->vulkan.get_device_extensions : nullptr,
            3, instance, system_id, capacity, count, buffer);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_create_vulkan_instance(
    XrInstance instance,
    const XrVulkanInstanceCreateInfoKHR* create_info,
    VkInstance* vulkan_instance,
    VkResult* vulkan_result) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        if (!dispatch || dispatch->vulkan.create_instance == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        const XrResult result = dispatch->vulkan.create_instance(
            instance, create_info, vulkan_instance, vulkan_result);
        VulkanExtensionSummary summary{};
        if (create_info != nullptr && create_info->vulkanCreateInfo != nullptr) {
            summary = summarize_vulkan_extension_array(
                create_info->vulkanCreateInfo->ppEnabledExtensionNames,
                create_info->vulkanCreateInfo->enabledExtensionCount);
        }
        log_vulkan_negotiation(
            4, summary.count, summary.bits,
            pack_negotiation_results(
                result, vulkan_result != nullptr ? *vulkan_result : VK_SUCCESS));
        return result;
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_create_vulkan_device(
    XrInstance instance,
    const XrVulkanDeviceCreateInfoKHR* create_info,
    VkDevice* vulkan_device,
    VkResult* vulkan_result) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        if (!dispatch || dispatch->vulkan.create_device == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        const XrResult result = dispatch->vulkan.create_device(
            instance, create_info, vulkan_device, vulkan_result);
        const VkDeviceCreateInfo* device_info =
            create_info != nullptr ? create_info->vulkanCreateInfo : nullptr;
        VulkanExtensionSummary summary{};
        if (device_info != nullptr) {
            summary = summarize_vulkan_extension_array(
                device_info->ppEnabledExtensionNames,
                device_info->enabledExtensionCount);
        }
        log_vulkan_negotiation(
            5, summary.count, summary.bits,
            pack_negotiation_results(
                result, vulkan_result != nullptr ? *vulkan_result : VK_SUCCESS));
        if (device_info != nullptr && device_info->pQueueCreateInfos != nullptr) {
            for (std::uint32_t index = 0;
                 index < device_info->queueCreateInfoCount;
                 ++index) {
                const auto& queue = device_info->pQueueCreateInfos[index];
                log_vulkan_negotiation(
                    6, queue.queueFamilyIndex, queue.queueCount);
            }
        }
        return result;
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_graphics_device(
    XrInstance instance,
    XrSystemId system_id,
    VkInstance vulkan_instance,
    VkPhysicalDevice* physical_device) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        if (!dispatch || dispatch->vulkan.get_graphics_device == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        log_vulkan_negotiation(7, 1);
        return dispatch->vulkan.get_graphics_device(
            instance, system_id, vulkan_instance, physical_device);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_graphics_device2(
    XrInstance instance,
    const XrVulkanGraphicsDeviceGetInfoKHR* get_info,
    VkPhysicalDevice* physical_device) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        if (!dispatch || dispatch->vulkan.get_graphics_device2 == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        log_vulkan_negotiation(7, 2);
        return dispatch->vulkan.get_graphics_device2(
            instance, get_info, physical_device);
    });
}

XrResult get_vulkan_requirements_recorded(
    PFN_GetVulkanGraphicsRequirements next,
    std::uint64_t which,
    XrInstance instance,
    XrSystemId system_id,
    XrGraphicsRequirementsVulkanKHR* requirements) {
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    const XrResult result = next(instance, system_id, requirements);
    if (XR_SUCCEEDED(result) && requirements != nullptr) {
        log_vulkan_negotiation(
            8, which, requirements->minApiVersionSupported,
            requirements->maxApiVersionSupported);
    }
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_graphics_requirements(
    XrInstance instance,
    XrSystemId system_id,
    XrGraphicsRequirementsVulkanKHR* requirements) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        return get_vulkan_requirements_recorded(
            dispatch ? dispatch->vulkan.get_graphics_requirements : nullptr,
            1, instance, system_id, requirements);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_vulkan_graphics_requirements2(
    XrInstance instance,
    XrSystemId system_id,
    XrGraphicsRequirementsVulkanKHR* requirements) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        return get_vulkan_requirements_recorded(
            dispatch ? dispatch->vulkan.get_graphics_requirements2 : nullptr,
            2, instance, system_id, requirements);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_poll_event(
    XrInstance instance,
    XrEventDataBuffer* event_data);
XRAPI_ATTR XrResult XRAPI_CALL layer_enumerate_swapchain_images(
    XrSwapchain swapchain,
    std::uint32_t image_capacity_input,
    std::uint32_t* image_count_output,
    XrSwapchainImageBaseHeader* images);
XRAPI_ATTR XrResult XRAPI_CALL layer_acquire_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageAcquireInfo* acquire_info,
    std::uint32_t* index);
XRAPI_ATTR XrResult XRAPI_CALL layer_wait_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageWaitInfo* wait_info);
XRAPI_ATTR XrResult XRAPI_CALL layer_release_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageReleaseInfo* release_info);

template <typename Function>
XrResult expose_intercept(
    const std::shared_ptr<Dispatch>& dispatch,
    Function next_function,
    Function layer_function,
    PFN_xrVoidFunction* output) {
    if (!dispatch || next_function == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    *output = reinterpret_cast<PFN_xrVoidFunction>(layer_function);
    return XR_SUCCESS;
}

// The loader is the module that exports the two global entry points
// without negotiating as a layer or a runtime. Looked up by name first,
// then by exports, for the applications that carry it under another name.
[[nodiscard]] PFN_xrGetInstanceProcAddr find_loader_get_instance_proc_addr() noexcept {
    const auto loader_entry = [](HMODULE module) noexcept -> PFN_xrGetInstanceProcAddr {
        using optiscaler_bootstrap::find_export;
        if (module == nullptr ||
            find_export(module, "xrNegotiateLoaderApiLayerInterface") != nullptr ||
            find_export(module, "xrNegotiateLoaderRuntimeInterface") != nullptr ||
            find_export(module, "xrEnumerateApiLayerProperties") == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<PFN_xrGetInstanceProcAddr>(
            find_export(module, "xrGetInstanceProcAddr"));
    };
    if (const auto entry = loader_entry(GetModuleHandleW(L"openxr_loader.dll"))) {
        return entry;
    }
    std::vector<HMODULE> modules(256);
    DWORD bytes = 0;
    using optiscaler_bootstrap::enumerate_modules;
    if (!enumerate_modules(
            modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes)) {
        return nullptr;
    }
    if (bytes > modules.size() * sizeof(HMODULE)) {
        modules.resize(bytes / sizeof(HMODULE));
        if (!enumerate_modules(
                modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes)) {
            return nullptr;
        }
    }
    const std::size_t count = std::min(modules.size(), static_cast<std::size_t>(bytes / sizeof(HMODULE)));
    for (std::size_t index = 0; index < count; ++index) {
        if (const auto entry = loader_entry(modules[index])) {
            return entry;
        }
    }
    return nullptr;
}

// A layer above this one may ask for the global functions before any
// instance exists. Cheeky Foveated DLSS's layer probes
// xrEnumerateInstanceExtensionProperties through the next
// xrGetInstanceProcAddr with XR_NULL_HANDLE, the way the loader probes a
// runtime, to decide whether to enable XR_EXT_eye_gaze_interaction; a
// runtime answers, and answering "unsupported" here made it conclude the
// headset had no eye tracking whenever this layer sat beneath it. There is
// no next entry point to forward to yet - the loader hands one over only
// with xrCreateApiLayerInstance - so the global functions come from the
// loader itself, which is what the application reaches with the same call.
XrResult resolve_global_function(const char* name, PFN_xrVoidFunction* function) noexcept {
    if (std::strcmp(name, "xrEnumerateInstanceExtensionProperties") != 0 &&
        std::strcmp(name, "xrEnumerateApiLayerProperties") != 0) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    const PFN_xrGetInstanceProcAddr loader = find_loader_get_instance_proc_addr();
    if (loader == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    const XrResult result = loader(XR_NULL_HANDLE, name, function);
    if (XR_FAILED(result) || *function == nullptr) {
        *function = nullptr;
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    return XR_SUCCESS;
}

XrResult layer_get_instance_proc_addr_impl(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
    if (name == nullptr || function == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *function = nullptr;

    if (std::strcmp(name, "xrGetInstanceProcAddr") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(layer_get_instance_proc_addr);
        return XR_SUCCESS;
    }

    if (instance == XR_NULL_HANDLE) {
        return resolve_global_function(name, function);
    }
    const auto dispatch = find_dispatch(instance);
    if (!dispatch) {
        return XR_ERROR_HANDLE_INVALID;
    }

    if (std::strcmp(name, "xrDestroyInstance") == 0) {
        return expose_intercept(dispatch, dispatch->destroy_instance, layer_destroy_instance, function);
    }
    if (std::strcmp(name, "xrCreateSession") == 0) {
        return expose_intercept(dispatch, dispatch->create_session, layer_create_session, function);
    }
    if (std::strcmp(name, "xrDestroySession") == 0) {
        return expose_intercept(dispatch, dispatch->destroy_session, layer_destroy_session, function);
    }
    if (std::strcmp(name, "xrBeginSession") == 0) {
        return expose_intercept(dispatch, dispatch->begin_session, layer_begin_session, function);
    }
    if (std::strcmp(name, "xrEndSession") == 0) {
        return expose_intercept(dispatch, dispatch->end_session, layer_end_session, function);
    }
    if (std::strcmp(name, "xrWaitFrame") == 0) {
        return expose_intercept(dispatch, dispatch->wait_frame, layer_wait_frame, function);
    }
    if (std::strcmp(name, "xrBeginFrame") == 0) {
        return expose_intercept(dispatch, dispatch->begin_frame, layer_begin_frame, function);
    }
    if (std::strcmp(name, "xrEndFrame") == 0) {
        return expose_intercept(dispatch, dispatch->end_frame, layer_end_frame, function);
    }
    if (std::strcmp(name, "xrCreateSwapchain") == 0) {
        return expose_intercept(dispatch, dispatch->create_swapchain, layer_create_swapchain, function);
    }
    if (std::strcmp(name, "xrDestroySwapchain") == 0) {
        return expose_intercept(dispatch, dispatch->destroy_swapchain, layer_destroy_swapchain, function);
    }
    if (std::strcmp(name, "xrDestroySpace") == 0) {
        return expose_intercept(
            dispatch, dispatch->destroy_space, layer_destroy_space, function);
    }
    if (std::strcmp(name, "xrPollEvent") == 0) {
        return expose_intercept(
            dispatch, dispatch->poll_event, layer_poll_event, function);
    }
    if (std::strcmp(name, "xrEnumerateSwapchainImages") == 0) {
        return expose_intercept(
            dispatch,
            dispatch->enumerate_swapchain_images,
            layer_enumerate_swapchain_images,
            function);
    }
    if (std::strcmp(name, "xrAcquireSwapchainImage") == 0) {
        return expose_intercept(
            dispatch,
            dispatch->acquire_swapchain_image,
            layer_acquire_swapchain_image,
            function);
    }
    if (std::strcmp(name, "xrWaitSwapchainImage") == 0) {
        return expose_intercept(
            dispatch,
            dispatch->wait_swapchain_image,
            layer_wait_swapchain_image,
            function);
    }
    if (std::strcmp(name, "xrReleaseSwapchainImage") == 0) {
        return expose_intercept(
            dispatch,
            dispatch->release_swapchain_image,
            layer_release_swapchain_image,
            function);
    }

    // Vulkan negotiation: recorded, then forwarded unchanged. Only offered
    // where the runtime has the function, so the application sees exactly
    // the extensions it would without the layer.
    const struct {
        const char* name;
        PFN_xrVoidFunction next;
        PFN_xrVoidFunction layer;
    } vulkan_intercepts[] = {
        {"xrGetVulkanInstanceExtensionsKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_instance_extensions),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_instance_extensions)},
        {"xrGetVulkanDeviceExtensionsKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_device_extensions),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_device_extensions)},
        {"xrCreateVulkanInstanceKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.create_instance),
         reinterpret_cast<PFN_xrVoidFunction>(layer_create_vulkan_instance)},
        {"xrCreateVulkanDeviceKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.create_device),
         reinterpret_cast<PFN_xrVoidFunction>(layer_create_vulkan_device)},
        {"xrGetVulkanGraphicsDeviceKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_graphics_device),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_graphics_device)},
        {"xrGetVulkanGraphicsDevice2KHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_graphics_device2),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_graphics_device2)},
        {"xrGetVulkanGraphicsRequirementsKHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_graphics_requirements),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_graphics_requirements)},
        {"xrGetVulkanGraphicsRequirements2KHR",
         reinterpret_cast<PFN_xrVoidFunction>(dispatch->vulkan.get_graphics_requirements2),
         reinterpret_cast<PFN_xrVoidFunction>(layer_get_vulkan_graphics_requirements2)},
    };
    for (const auto& intercept : vulkan_intercepts) {
        if (std::strcmp(name, intercept.name) == 0 && intercept.next != nullptr) {
            *function = intercept.layer;
            return XR_SUCCESS;
        }
    }

    return dispatch->get_instance_proc_addr(instance, name, function);
}

XrResult layer_create_api_layer_instance_impl(
    const XrInstanceCreateInfo* create_info,
    const XrApiLayerCreateInfo* layer_info,
    XrInstance* instance) {
    if (create_info == nullptr || layer_info == nullptr || instance == nullptr ||
        layer_info->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO ||
        layer_info->structVersion < XR_API_LAYER_CREATE_INFO_STRUCT_VERSION ||
        layer_info->structSize < sizeof(XrApiLayerCreateInfo) ||
        layer_info->nextInfo == nullptr ||
        layer_info->nextInfo->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO ||
        layer_info->nextInfo->structVersion < XR_API_LAYER_NEXT_INFO_STRUCT_VERSION ||
        layer_info->nextInfo->structSize < sizeof(XrApiLayerNextInfo) ||
        std::strcmp(layer_info->nextInfo->layerName, kLayerName) != 0 ||
        layer_info->nextInfo->nextGetInstanceProcAddr == nullptr ||
        layer_info->nextInfo->nextCreateApiLayerInstance == nullptr) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    XrApiLayerCreateInfo next_layer_info = *layer_info;
    next_layer_info.nextInfo = layer_info->nextInfo->next;

    const PFN_xrGetInstanceProcAddr next_get_instance_proc_addr =
        layer_info->nextInfo->nextGetInstanceProcAddr;
    const PFN_xrCreateApiLayerInstance next_create_api_layer_instance =
        layer_info->nextInfo->nextCreateApiLayerInstance;

    auto dispatch = std::make_shared<Dispatch>();
    dispatch->get_instance_proc_addr = next_get_instance_proc_addr;

    // The D3D11 bridge needs XR_KHR_D3D12_enable on the instance, which the
    // application did not ask for. Added here, only when the ini asks for
    // the bridge, the application enabled D3D11 and the runtime lists D3D12;
    // anything short of that leaves the instance as the application made it.
    XrInstanceCreateInfo bridged_create_info{};
    std::vector<const char*> bridged_extensions;
    const XrInstanceCreateInfo* forwarded_create_info = create_info;
    bool bridge_extension_added = false;
    bool bridge_requested_by_ini = false;
    bool asked_d3d11 = false;
    bool asked_d3d12 = false;
    // DCS VR Control (0008): see Dispatch::get_visibility_mask.
    bool asked_visibility_mask = false;
    bool visibility_mask_added = false;
    // DCS Control (0016): `[ofxr] visibility_mask=0` turns the feature off
    // also when the application enabled XR_KHR_visibility_mask itself.
    const bool visibility_mask_enabled =
        xrfg::implicit_layer::read_visibility_mask(current_layer_directory());
    try {
        for (std::uint32_t index = 0; index < create_info->enabledExtensionCount; ++index) {
            const char* const extension = create_info->enabledExtensionNames[index];
            if (extension == nullptr) continue;
            if (std::string_view(extension) == "XR_KHR_D3D11_enable") asked_d3d11 = true;
            if (std::string_view(extension) == "XR_KHR_D3D12_enable") asked_d3d12 = true;
            if (std::string_view(extension) == "XR_KHR_visibility_mask") {
                asked_visibility_mask = true;
            }
        }
        // A game that enabled XR_KHR_D3D12_enable itself - Assetto Corsa
        // and SkyrimVR enable every graphics extension the runtime lists -
        // needs nothing added; the bridge then decides at xrCreateSession
        // on the binding it sees.
        bridge_requested_by_ini =
            xrfg::implicit_layer::read_d3d11_bridge(current_layer_directory());
        if (asked_d3d11 && !asked_d3d12 && bridge_requested_by_ini) {
            PFN_xrEnumerateInstanceExtensionProperties enumerate_extensions = nullptr;
            bool runtime_has_d3d12 = false;
            if (XR_SUCCEEDED(next_get_instance_proc_addr(
                    XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
                    reinterpret_cast<PFN_xrVoidFunction*>(&enumerate_extensions))) &&
                enumerate_extensions != nullptr) {
                std::uint32_t count = 0;
                if (XR_SUCCEEDED(enumerate_extensions(nullptr, 0, &count, nullptr)) && count > 0) {
                    std::vector<XrExtensionProperties> properties(
                        count, XrExtensionProperties{XR_TYPE_EXTENSION_PROPERTIES});
                    if (XR_SUCCEEDED(enumerate_extensions(
                            nullptr, count, &count, properties.data()))) {
                        for (std::uint32_t index = 0; index < count; ++index) {
                            if (std::string_view(properties[index].extensionName) ==
                                "XR_KHR_D3D12_enable") {
                                runtime_has_d3d12 = true;
                            }
                        }
                    }
                }
            }
            if (runtime_has_d3d12) {
                bridged_extensions.assign(
                    create_info->enabledExtensionNames,
                    create_info->enabledExtensionNames + create_info->enabledExtensionCount);
                bridged_extensions.push_back("XR_KHR_D3D12_enable");
                bridged_create_info = *create_info;
                bridged_create_info.enabledExtensionNames = bridged_extensions.data();
                bridged_create_info.enabledExtensionCount =
                    static_cast<std::uint32_t>(bridged_extensions.size());
                forwarded_create_info = &bridged_create_info;
                bridge_extension_added = true;
            }
        }
        // DCS VR Control (0008): the runtime's visibility mask, for the
        // generated frames' final draw, when it lists the extension and the
        // ini leaves it on (`[ofxr] visibility_mask`).
        if (!asked_visibility_mask && visibility_mask_enabled) {
            PFN_xrEnumerateInstanceExtensionProperties enumerate_extensions = nullptr;
            bool runtime_has_mask = false;
            if (XR_SUCCEEDED(next_get_instance_proc_addr(
                    XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
                    reinterpret_cast<PFN_xrVoidFunction*>(&enumerate_extensions))) &&
                enumerate_extensions != nullptr) {
                std::uint32_t count = 0;
                if (XR_SUCCEEDED(enumerate_extensions(nullptr, 0, &count, nullptr)) && count > 0) {
                    std::vector<XrExtensionProperties> properties(
                        count, XrExtensionProperties{XR_TYPE_EXTENSION_PROPERTIES});
                    if (XR_SUCCEEDED(enumerate_extensions(
                            nullptr, count, &count, properties.data()))) {
                        for (std::uint32_t index = 0; index < count; ++index) {
                            runtime_has_mask = runtime_has_mask ||
                                std::string_view(properties[index].extensionName) ==
                                    "XR_KHR_visibility_mask";
                        }
                    }
                }
            }
            if (runtime_has_mask) {
                if (forwarded_create_info == create_info) {
                    bridged_extensions.assign(
                        create_info->enabledExtensionNames,
                        create_info->enabledExtensionNames +
                            create_info->enabledExtensionCount);
                    bridged_create_info = *create_info;
                }
                bridged_extensions.push_back("XR_KHR_visibility_mask");
                bridged_create_info.enabledExtensionNames = bridged_extensions.data();
                bridged_create_info.enabledExtensionCount =
                    static_cast<std::uint32_t>(bridged_extensions.size());
                forwarded_create_info = &bridged_create_info;
                visibility_mask_added = true;
            }
        }
    } catch (...) {
        forwarded_create_info = create_info;
        bridge_extension_added = false;
        visibility_mask_added = false;
    }

    XrInstance created_instance = XR_NULL_HANDLE;
    const XrResult result = next_create_api_layer_instance(
        forwarded_create_info,
        &next_layer_info,
        &created_instance);
    if (XR_FAILED(result)) {
        return result;
    }

    const bool loaded =
        load_function(next_get_instance_proc_addr, created_instance, "xrDestroyInstance", dispatch->destroy_instance) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrCreateSession", dispatch->create_session) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrDestroySession", dispatch->destroy_session) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrBeginSession", dispatch->begin_session) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrEndSession", dispatch->end_session) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrWaitFrame", dispatch->wait_frame) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrBeginFrame", dispatch->begin_frame) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrEndFrame", dispatch->end_frame) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrCreateSwapchain", dispatch->create_swapchain) &&
        load_function(next_get_instance_proc_addr, created_instance, "xrDestroySwapchain", dispatch->destroy_swapchain) &&
        // Best effort, deliberately not a load requirement: a runtime without
        // it keeps working, it just never has a space settled before destroy.
        (static_cast<void>(load_function(
             next_get_instance_proc_addr,
             created_instance,
             "xrDestroySpace",
             dispatch->destroy_space)),
         true) &&
        // Best effort, deliberately not a load requirement: a runtime without
        // it keeps working, the recorder just never sees a state transition.
        (static_cast<void>(load_function(
             next_get_instance_proc_addr,
             created_instance,
             "xrPollEvent",
             dispatch->poll_event)),
         true) &&
        load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrEnumerateSwapchainImages",
            dispatch->enumerate_swapchain_images) &&
        load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrAcquireSwapchainImage",
            dispatch->acquire_swapchain_image) &&
        load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrWaitSwapchainImage",
            dispatch->wait_swapchain_image) &&
        load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrReleaseSwapchainImage",
            dispatch->release_swapchain_image);
    if (!loaded) {
        if (dispatch->destroy_instance != nullptr) {
            dispatch->destroy_instance(created_instance);
        }
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    // DCS VR Control (0008): see Dispatch::get_visibility_mask.
    if (visibility_mask_enabled && (visibility_mask_added || asked_visibility_mask)) {
        static_cast<void>(load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrGetVisibilityMaskKHR",
            dispatch->get_visibility_mask));
        dispatch->visibility_mask_added = visibility_mask_added;
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::visibility_mask,
        1,
        dispatch->get_visibility_mask == nullptr ? 0U
            : visibility_mask_added             ? 1U
                                                : 2U,
        0,
        0);

    PFN_xrGetInstanceProperties get_instance_properties = nullptr;
    if (load_function(
            next_get_instance_proc_addr,
            created_instance,
            "xrGetInstanceProperties",
            get_instance_properties)) {
        XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
        if (XR_SUCCEEDED(get_instance_properties(created_instance, &properties))) {
            dispatch->runtime_version = properties.runtimeVersion;
            dispatch->runtime_name = properties.runtimeName;
            dispatch->steamvr_runtime =
                std::string_view(dispatch->runtime_name).find("SteamVR") !=
                std::string_view::npos;
        }
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::runtime_identity,
        dispatch->steamvr_runtime ? 1 : 0,
        dispatch->runtime_version,
        dispatch->runtime_name.size(),
        runtime_name_hash(dispatch->runtime_name));

    // Which graphics API the application asked the runtime for, and the
    // runtime's Vulkan entry points, recorded before the layer supports
    // Vulkan. A function the application did not enable fails to load and is
    // simply not intercepted.
    {
        std::uint64_t graphics_extensions = 0;
        for (std::uint32_t index = 0;
             index < create_info->enabledExtensionCount;
             ++index) {
            const char* const extension =
                create_info->enabledExtensionNames[index];
            if (extension == nullptr) {
                continue;
            }
            const std::string_view name(extension);
            if (name == "XR_KHR_vulkan_enable") graphics_extensions |= 1ULL;
            if (name == "XR_KHR_vulkan_enable2") graphics_extensions |= 2ULL;
            if (name == "XR_KHR_D3D11_enable") graphics_extensions |= 4ULL;
            if (name == "XR_KHR_D3D12_enable") graphics_extensions |= 8ULL;
            if (name == "XR_KHR_opengl_enable") graphics_extensions |= 16ULL;
        }
        log_vulkan_negotiation(1, graphics_extensions);
        auto& vulkan = dispatch->vulkan;
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanInstanceExtensionsKHR", vulkan.get_instance_extensions));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanDeviceExtensionsKHR", vulkan.get_device_extensions));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrCreateVulkanInstanceKHR", vulkan.create_instance));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrCreateVulkanDeviceKHR", vulkan.create_device));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanGraphicsDeviceKHR", vulkan.get_graphics_device));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanGraphicsDevice2KHR", vulkan.get_graphics_device2));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanGraphicsRequirementsKHR", vulkan.get_graphics_requirements));
        static_cast<void>(load_function(next_get_instance_proc_addr, created_instance,
            "xrGetVulkanGraphicsRequirements2KHR", vulkan.get_graphics_requirements2));
        // The bridge decision, on every instance: a the graphics extensions
        // the application enabled (4 D3D11, 8 D3D12), b whether the ini asks
        // for the bridge, c whether the extension was added. result 0 with
        // c=1 is the bridge armed; -1 is an added extension whose
        // requirements call the runtime then failed to hand out.
        const bool d3d12_on_instance = bridge_extension_added || asked_d3d12;
        if (bridge_requested_by_ini && asked_d3d11 && d3d12_on_instance) {
            dispatch->d3d11_bridge = load_function(
                next_get_instance_proc_addr, created_instance,
                "xrGetD3D12GraphicsRequirementsKHR",
                dispatch->get_d3d12_graphics_requirements);
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::d3d11_bridge,
            bridge_requested_by_ini && asked_d3d11 && d3d12_on_instance &&
                    !dispatch->d3d11_bridge
                ? -1
                : 0,
            graphics_extensions,
            bridge_requested_by_ini ? 1 : 0,
            (bridge_extension_added ? 1ULL : 0ULL) |
                (dispatch->d3d11_bridge ? 2ULL : 0ULL));
    }

    try {
        std::scoped_lock lock(g_state_mutex);
        g_instances[created_instance] = dispatch;
    } catch (const std::bad_alloc&) {
        dispatch->destroy_instance(created_instance);
        return XR_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        dispatch->destroy_instance(created_instance);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    *instance = created_instance;
    return result;
}

XrResult layer_destroy_instance_impl(XrInstance instance) {
    const auto dispatch = find_dispatch(instance);
    if (!dispatch || dispatch->destroy_instance == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    for (const auto& session_state : find_sessions(dispatch)) {
        stop_continuous_presenter(session_state);
        session_state->fps_overlay.reset();
    }
    for (const auto& swapchain_state : find_swapchains(dispatch)) {
        std::scoped_lock call_lock(swapchain_state->call_mutex);
        drain_swapchain_gpu(swapchain_state);
        destroy_frame_generation_swapchains(swapchain_state);
    }

    bool last_instance = false;
    const XrResult result = dispatch->destroy_instance(instance);
    if (XR_SUCCEEDED(result)) {
        std::scoped_lock lock(g_state_mutex);
        for (auto iterator = g_sessions.begin(); iterator != g_sessions.end();) {
            if (iterator->second->dispatch == dispatch) {
                iterator = g_sessions.erase(iterator);
            } else {
                ++iterator;
            }
        }
        for (auto iterator = g_swapchains.begin(); iterator != g_swapchains.end();) {
            if (iterator->second->session->dispatch == dispatch) {
                iterator = g_swapchains.erase(iterator);
            } else {
                ++iterator;
            }
        }
        g_instances.erase(instance);
        last_instance = g_instances.empty();
    }
    if (last_instance) {
        // The connection must not outlive the instance. See
        // SteamVrDelivery::release_process_connection() for why that is not in
        // conflict with it having to outlive every session.
        xrfg::SteamVrDelivery::release_process_connection();
    }
    return result;
}

XrResult layer_create_session_impl(
    XrInstance instance,
    const XrSessionCreateInfo* create_info,
    XrSession* session) {
    const auto dispatch = find_dispatch(instance);
    if (!dispatch || dispatch->create_session == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    if (session == nullptr) {
        return dispatch->create_session(instance, create_info, session);
    }

    auto state = std::make_shared<SessionState>(dispatch);
    // DCS Control (0066): the ini's optical flow keys as they are now (a
    // later session in the same process included: the control's settings
    // were read once, at the first), then followed on the watcher's thread.
    // Made before the session reads the rest of the ini below, so a
    // start-only key's baseline is the one this session starts with.
    try {
        state->live_ini = std::make_unique<xrfg::embedded::LiveIniWatcher>(current_layer_directory());
    } catch (...) {
    }
    const auto initial_control = xrfg::embedded::snapshot();
    state->optical_flow_backend = static_cast<xrfg::D3D12OpticalFlowBackend>(initial_control.desired.backend);
    state->nvidia_options = {
        static_cast<xrfg::D3D12NvidiaPerformancePreset>(initial_control.desired.preset),
        static_cast<xrfg::D3D12NvidiaInputScale>(initial_control.desired.scale),
        initial_control.desired.backward,
        // DCS Control (0030): fixed for the session.
        xrfg::implicit_layer::read_nvidia_occlusion_aware(current_layer_directory()),
        // DCS Control (0031): fixed for the session.
        xrfg::implicit_layer::read_cockpit_mask(current_layer_directory()),
        // DCS Control (0034): fixed for the session.
        xrfg::implicit_layer::read_cockpit_parallax_limit(current_layer_directory()),
        // DCS Control (0035): fixed for the session (with cockpit_mask).
        xrfg::implicit_layer::read_cockpit_mask(current_layer_directory()) &&
            xrfg::implicit_layer::read_cockpit_depth(current_layer_directory()),
        // DCS Control (0036): fixed for the session (with cockpit_mask).
        xrfg::implicit_layer::read_cockpit_mask(current_layer_directory()) &&
            xrfg::implicit_layer::read_dcs_motion(current_layer_directory())};
    // One display period of extra depth, bought with one display period of
    // latency: every synthetic is held until it is a period old, so synthesis
    // gets a period to finish instead of the gap the game leaves. On by
    // default; the tray's "Prefer FPS over latency" turns it off for anyone
    // who would rather not pay the latency. Fixed for the session - it sets
    // the private swapchain rings and the admission bounds.
    state->deep_pipeline =
        xrfg::implicit_layer::read_deep_pipeline(current_layer_directory());
    // DCS Control (0050).
    state->pipelined_deep_hold =
        xrfg::implicit_layer::read_pipelined_deep_hold(current_layer_directory());
    state->async_arm =
        xrfg::implicit_layer::read_async_arm(current_layer_directory());
    const bool triple_requested =
        xrfg::implicit_layer::read_triple_frame_gen(current_layer_directory());
    // DCS VR Control: adaptive 2X/3X and the display time correction.
    const bool adaptive_requested =
        xrfg::implicit_layer::read_adaptive_frame_gen(current_layer_directory());
    state->display_time_correction_enabled =
        xrfg::implicit_layer::read_display_time_correction(
            current_layer_directory());
    // DCS VR Control (0006).
    state->late_frame_skip_enabled =
        xrfg::implicit_layer::read_late_frame_skip(current_layer_directory());
    // DCS VR Control (0010).
    state->smooth_cursor =
        xrfg::implicit_layer::read_smooth_cursor(current_layer_directory());
    state->cursor_templates_directory =
        xrfg::implicit_layer::read_cursor_templates(current_layer_directory());
    // DCS VR Control (0007).
    state->diag_vram =
        xrfg::implicit_layer::read_diag_vram(current_layer_directory());
    // DCS Control (0031).
    state->cockpit_mask_enabled = state->nvidia_options.cockpit_mask;
    // DCS Control (0049): fixed for the session (with cockpit_mask).
    state->nvidia_options.hud_symbology = state->nvidia_options.cockpit_mask &&
        xrfg::implicit_layer::read_hud_symbology(current_layer_directory());
    {
        xrfg::latency::AdaptiveConfig adaptive_config{};
        adaptive_config.probe =
            xrfg::implicit_layer::read_adaptive_probe(current_layer_directory());
        state->adaptive_controller =
            xrfg::latency::AdaptiveFrameGenController(adaptive_config);
    }
    state->adaptive_ini_triple = triple_requested;
    state->vulkan_support =
        xrfg::implicit_layer::read_vulkan_support(current_layer_directory());
    state->menu_enabled = initial_control.desired.enabled;
    state->dlss_motion_vectors = initial_control.desired.motion_vectors == 1;
    state->control_revision = initial_control.revision;
    xrfg::embedded::applied(state->control_id, state->control_revision, state->menu_enabled, 0);
    XrStructureType binding_structure_type = XR_TYPE_UNKNOWN;
    if (create_info != nullptr) {
        auto* next = static_cast<const XrBaseInStructure*>(create_info->next);
        while (next != nullptr) {
            if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
                const auto* binding =
                    reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(next);
                state->graphics_binding = SessionGraphicsBinding::d3d11;
                binding_structure_type = next->type;
                state->d3d11_device = binding->device;
                if (state->d3d11_device) {
                    state->d3d11_device->GetImmediateContext(
                        state->d3d11_context.ReleaseAndGetAddressOf());
                    Microsoft::WRL::ComPtr<ID3D11Device5> device5;
                    if (SUCCEEDED(state->d3d11_device.As(&device5))) {
                        state->graphics_binding_capabilities |= 1ULL;
                    }
                    if ((state->d3d11_device->GetCreationFlags() &
                         D3D11_CREATE_DEVICE_SINGLETHREADED) != 0) {
                        state->single_threaded_d3d11 = true;
                        state->graphics_binding_capabilities |= 32ULL;
                    }
                    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> context4;
                    if (state->d3d11_context &&
                        SUCCEEDED(state->d3d11_context.As(&context4))) {
                        state->graphics_binding_capabilities |= 2ULL;
                    }
                }
                break;
            }
            if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
                const auto* binding = reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(next);
                state->graphics_binding = SessionGraphicsBinding::d3d12;
                binding_structure_type = next->type;
                state->d3d12_device = binding->device;
                state->d3d12_queue = binding->queue;
                break;
            }
            if (next->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) {
                state->graphics_binding = SessionGraphicsBinding::vulkan;
                binding_structure_type = next->type;
                const auto* binding =
                    reinterpret_cast<const XrGraphicsBindingVulkanKHR*>(next);
                state->vulkan_binding = xrfg::VulkanSessionBinding{
                    binding->instance,
                    binding->physicalDevice,
                    binding->device,
                    binding->queueFamilyIndex,
                    binding->queueIndex};
                log_vulkan_negotiation(
                    9,
                    reinterpret_cast<std::uintptr_t>(binding->device),
                    binding->queueFamilyIndex,
                    binding->queueIndex);
                probe_vulkan_interop_support(*binding);
                break;
            }
            if (next->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR) {
                state->graphics_binding = SessionGraphicsBinding::opengl;
                binding_structure_type = next->type;
                break;
            }
            next = next->next;
        }
    }

    // Hand the runtime a queue of the layer's own on a native D3D12 session:
    // see SessionState::binding_queue. SteamVR only: it is the runtime whose
    // compositor was measured judging readiness from the binding queue;
    // nothing measured on another runtime shows a gain from it, so they keep
    // the application's queue. The binding has
    // to be the first structure chained on the create info for the
    // substitution to be made without copying structures the layer does not
    // know; every application seen chains it first. Anything that fails here
    // leaves the runtime with the application's queue, which every path
    // downstream also handles.
    XrSessionCreateInfo substituted_info{};
    XrGraphicsBindingD3D12KHR substituted_binding{};
    const XrSessionCreateInfo* forwarded_info = create_info;
    // The D3D11 bridge: see SessionState::d3d11_bridge. From here the
    // session is a D3D12 one for every path below, and the runtime gets a
    // D3D12 binding on the layer's device. Anything that fails leaves the
    // D3D11 binding as the application made it.
    XrGraphicsBindingD3D12KHR bridge_binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    const void* d3d11_binding_next = nullptr;
    if (create_info != nullptr) {
        for (auto* next = static_cast<const XrBaseInStructure*>(create_info->next);
             next != nullptr; next = next->next) {
            if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
                d3d11_binding_next = next->next;
            }
        }
    }
    if (dispatch->d3d11_bridge &&
        dispatch->get_d3d12_graphics_requirements != nullptr &&
        state->graphics_binding == SessionGraphicsBinding::d3d11 &&
        create_info != nullptr && state->d3d11_device && state->d3d11_context) {
        XrGraphicsRequirementsD3D12KHR requirements{
            XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
        const XrResult requirements_result =
            dispatch->get_d3d12_graphics_requirements(
                instance, create_info->systemId, &requirements);
        Microsoft::WRL::ComPtr<ID3D12Device> bridge_device;
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> bridge_queue;
        HRESULT device_result = E_FAIL;
        if (XR_SUCCEEDED(requirements_result)) {
            device_result = xrfg::create_d3d12_device_for_d3d11(
                state->d3d11_device.Get(),
                bridge_device.ReleaseAndGetAddressOf(),
                bridge_queue.ReleaseAndGetAddressOf());
        }
        if (XR_SUCCEEDED(requirements_result) && SUCCEEDED(device_result) &&
            bridge_device && bridge_queue) {
            auto bridge = std::make_unique<SessionState::D3D11Bridge>();
            bridge->device = std::move(state->d3d11_device);
            bridge->context = std::move(state->d3d11_context);
            state->d3d11_device.Reset();
            state->d3d11_context.Reset();
            state->d3d11_bridge = std::move(bridge);
            state->d3d12_device = std::move(bridge_device);
            state->d3d12_queue = std::move(bridge_queue);
            state->graphics_binding = SessionGraphicsBinding::d3d12;
            state->single_threaded_d3d11 = false;
            state->graphics_binding_capabilities |= 128ULL;
            // DCS VR Control (0008): see SwapchainState::lazy.
            state->lazy_runtime_swapchains =
                xrfg::implicit_layer::read_lazy_runtime_swapchains(
                    current_layer_directory());
            state->lazy_runtime_reclaim = std::chrono::milliseconds(
                xrfg::implicit_layer::read_lazy_runtime_reclaim_ms(
                    current_layer_directory()));
            bridge_binding.device = state->d3d12_device.Get();
            bridge_binding.queue = state->d3d12_queue.Get();
            // Whatever the application chained after its binding stays
            // chained, after ours.
            bridge_binding.next = d3d11_binding_next;
            substituted_info = *create_info;
            substituted_info.next = &bridge_binding;
            forwarded_info = &substituted_info;
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                1,
                0,
                0,
                static_cast<std::uint64_t>(requirements.adapterLuid.LowPart));
        } else {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                XR_FAILED(requirements_result)
                    ? static_cast<std::int64_t>(requirements_result)
                    : static_cast<std::int64_t>(device_result),
                0,
                XR_FAILED(requirements_result) ? 1 : 2,
                0);
        }
    }
    // Decided here, once the binding is final: a D3D11 session the bridge
    // took over is a D3D12 one by now. One left on the D3D11 interop stays
    // at a pair, because that interop publishes one synthetic.
    const bool triple_binding =
        state->graphics_binding == SessionGraphicsBinding::d3d12 ||
        state->graphics_binding == SessionGraphicsBinding::vulkan;
    state->deep_pipeline_configured = state->deep_pipeline;
    // DCS VR Control (0007): 3X takes the deeper pipeline too, on a D3D12
    // binding (the D3D11 bridge's included), where the presenter can put the
    // one re-presented slot it needs; see xrfg::latency::TripleDepth. A
    // Vulkan session never takes a presenter and stays at 3X's shallow depth.
    state->triple_deep_supported =
        state->graphics_binding == SessionGraphicsBinding::d3d12;
    // DCS Control (0032): adaptive cadence keeps 2X's shape, whatever
    // triple_frame_gen says: each frame gets its own synthetics instead.
    state->cadence_configured =
        xrfg::implicit_layer::read_adaptive_cadence(current_layer_directory());
    // DCS Control (0070): how readily it passes frames through; the
    // controller keeps the configuration through every start().
    state->cadence_preference =
        xrfg::implicit_layer::read_cadence_preference(current_layer_directory());
    state->cadence_controller = xrfg::latency::CadenceController(
        xrfg::latency::cadence_config_for(
            xrfg::latency::cadence_preference_from(state->cadence_preference)));
    // DCS Control (0038): taken up with the synthesis queue below.
    const std::uint32_t parallel_eye_synthesis =
        xrfg::implicit_layer::read_parallel_eye_synthesis(current_layer_directory());
    const bool cadence_requested =
        state->cadence_configured && adaptive_requested && triple_binding;
    if (triple_requested && triple_binding && !cadence_requested) {
        state->frames_per_application_frame = 3;
        state->deep_pipeline =
            state->deep_pipeline_configured && state->triple_deep_supported;
    }
    state->triple_depth.arm(
        state->deep_pipeline, state->frames_per_application_frame);
    // Adaptive mode always reserves what 3X needs, the synthetic ring's two
    // slots, whatever the shape it starts in, so that it can switch: the
    // deeper pipeline's ring is the same one.
    state->two_slot_synthetic_ring =
        state->deep_pipeline || state->frames_per_application_frame > 2 ||
        (adaptive_requested && triple_binding);
    // DCS Control (0078): see SessionState::leader_lead_enabled.
    state->leader_lead_enabled = !dispatch->steamvr_runtime &&
        xrfg::implicit_layer::read_leader_lead(current_layer_directory());
    // DCS Control (0079): see SessionState::cadence_accountable_enabled and
    // test_leader_unwritten.
    state->test_leader_unwritten =
        GetEnvironmentVariableW(L"XRFG_TEST_LEADER_UNWRITTEN", nullptr, 0) != 0;
    state->cadence_accountable_enabled = !dispatch->steamvr_runtime &&
        xrfg::implicit_layer::read_cadence_accountable(current_layer_directory());
    // DCS Control (0034): adaptive at the shallow depth, starting in 2X, on a
    // D3D12 binding: the second slot waits for its first need.
    state->lazy_second_synthetic = state->two_slot_synthetic_ring &&
        !state->deep_pipeline && state->frames_per_application_frame <= 2 &&
        state->graphics_binding == SessionGraphicsBinding::d3d12 &&
        xrfg::implicit_layer::read_lazy_synthetic_slot(current_layer_directory());
    state->triple_switchable =
        triple_binding && state->two_slot_synthetic_ring;
    if (triple_binding && !state->triple_switchable) {
        state->fixed_frame_multiplier.hold();
    }
    if (adaptive_requested && state->triple_switchable) {
        state->adaptive_active = true;
        state->adaptive_controller.start(
            state->frames_per_application_frame,
            steady_nanoseconds(std::chrono::steady_clock::now()));
        state->readiness_probe = std::make_unique<ReadinessProbe>(
            state->adaptive_mutex, state->adaptive_controller,
            state->triple_slack_sink);
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::adaptive_switch,
            static_cast<std::int64_t>(xrfg::latency::AdaptiveReason::enabled),
            0,
            state->frames_per_application_frame,
            0);
        // DCS Control (0032): and adaptive cadence with it.
        if (cadence_requested) {
            state->cadence_controller.start(
                steady_nanoseconds(std::chrono::steady_clock::now()));
            state->cadence_hold = 2;
            state->cadence_running = true;
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::adaptive_switch,
                static_cast<std::int64_t>(xrfg::latency::AdaptiveReason::cadence),
                0,
                state->frames_per_application_frame,
                state->cadence_preference); // DCS Control (0070)
        }
    }
    state->display_time_corrector.mode = xrfg::latency::display_time_mode(
        state->frames_per_application_frame, state->deep_pipeline);
    // 700: the session's shape. a frames per application frame, b the deeper
    // pipeline, c whether 3X was asked for - or 2 when the record marks a
    // live change rather than the session's creation.
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition,
        700,
        state->frames_per_application_frame,
        state->deep_pipeline ? 1u : 0u,
        triple_requested ? 1u : 0u);
    // DCS VR Control (0007): and a D3D11 session the bridge took over, on
    // every runtime (`[ofxr] own_binding_queue`, on by default). The queue
    // the runtime was otherwise given is the bridge's own, and on it sit,
    // in submission order, the bridge's wait for the application's D3D11
    // rendering at each of its releases and - with no binding queue of its
    // own to defer them to - each frame's join to its synthesis, made at the
    // application's xrEndFrame. A runtime that judges a submission complete
    // by that queue (Pimax OpenXR) then sees every submission handed over
    // after the application's next frame wait for that frame's rendering
    // and synthesis, whatever it names: on a live DCS flight in 3X the
    // re-presented slots of the late-frame skip - a frame finished long
    // before - reached the queue 7-10 ms after their hand-over (p50, every
    // one of ~30 a second), and Pimax's own log counted 20-30 missed and
    // as many discarded frames a second with its GPU readout at 50-67%. With
    // a queue of the layer's own a submission waits only for what it names
    // (its own synthesis, joined at its hand-over), as on SteamVR.
    const bool own_binding_queue = dispatch->steamvr_runtime ||
        (state->d3d11_bridge &&
         xrfg::implicit_layer::read_own_binding_queue(current_layer_directory()));
    if (own_binding_queue &&
        state->graphics_binding == SessionGraphicsBinding::d3d12 &&
        create_info != nullptr && state->d3d12_device && state->d3d12_queue) {
        const auto* first = state->d3d11_bridge
            ? reinterpret_cast<const XrBaseInStructure*>(&bridge_binding)
            : static_cast<const XrBaseInStructure*>(create_info->next);
        if (first != nullptr && first->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
            D3D12_COMMAND_QUEUE_DESC binding_queue_description{};
            binding_queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            binding_queue_description.NodeMask =
                state->d3d12_queue->GetDesc().NodeMask;
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> binding_queue;
            Microsoft::WRL::ComPtr<ID3D12Fence> release_fence;
            Microsoft::WRL::ComPtr<ID3D12Fence> reacquire_fence;
            if (SUCCEEDED(state->d3d12_device->CreateCommandQueue(
                    &binding_queue_description,
                    IID_PPV_ARGS(binding_queue.GetAddressOf()))) &&
                SUCCEEDED(state->d3d12_device->CreateFence(
                    0, D3D12_FENCE_FLAG_NONE,
                    IID_PPV_ARGS(release_fence.GetAddressOf()))) &&
                SUCCEEDED(state->d3d12_device->CreateFence(
                    0, D3D12_FENCE_FLAG_NONE,
                    IID_PPV_ARGS(reacquire_fence.GetAddressOf())))) {
                substituted_binding =
                    *reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(first);
                substituted_binding.queue = binding_queue.Get();
                substituted_info = *create_info;
                substituted_info.next = &substituted_binding;
                forwarded_info = &substituted_info;
                state->binding_queue = std::move(binding_queue);
                state->app_release_fence = std::move(release_fence);
                state->reacquire_fence = std::move(reacquire_fence);
                state->graphics_binding_capabilities |= 16ULL;
            }
        }
    }

    XrSession created_session = XR_NULL_HANDLE;
    const XrResult result = dispatch->create_session(instance, forwarded_info, &created_session);
    if (XR_FAILED(result)) {
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::d3d11_bridge,
            static_cast<std::int64_t>(result),
            0,
            3,
            state->d3d11_bridge ? 1 : 0);
        return result;
    }
    state->handle = created_session;
    // Optional instrumentation cannot fail an otherwise valid session.
    try {
        state->steamvr_delivery =
            std::make_unique<xrfg::SteamVrDelivery>(dispatch->steamvr_runtime);
        state->fps_overlay = std::make_unique<xrfg::OpenXrFpsOverlay>(
            instance, created_session, create_info ? create_info->systemId : 0,
            dispatch->get_instance_proc_addr, dispatch->end_frame,
            // The overlay draws into swapchain images of its own, so it
            // draws on the queue the runtime orders those images against.
            state->d3d12_device.Get(), runtime_queue(*state),
            state->d3d11_device.Get(), current_layer_directory() / L"ofxr_bridge.ini",
            state->steamvr_delivery.get());
        // DCS Control (0042): its swapchain calls go through the session's
        // runtime-entry gate, as every other runtime call of the layer does.
        SessionState* const gated_session = state.get();
        state->fps_overlay->set_runtime_gate(
            [gated_session](const std::function<void()>& call) {
                return try_with_runtime_entry(gated_session, call);
            });
    } catch (...) {}
    // DCS Control (0019): with generation off ([ofxr] enabled=0, read once at
    // instance creation) nothing would ever use this D3D12 device and its
    // high-priority queue: the in-headset panel draws on the D3D11 device.
    if (state->graphics_binding == SessionGraphicsBinding::d3d11 && state->menu_enabled &&
        (state->graphics_binding_capabilities & 3ULL) == 3ULL) {
        const HRESULT bridge_device_result =
            xrfg::create_d3d12_device_for_d3d11(
                state->d3d11_device.Get(),
                state->d3d12_device.ReleaseAndGetAddressOf(),
                state->d3d12_queue.ReleaseAndGetAddressOf());
        if (SUCCEEDED(bridge_device_result)) {
            state->graphics_binding_capabilities |= 4ULL;
        } else {
            state->d3d12_device.Reset();
            state->d3d12_queue.Reset();
        }
    }
    // A Vulkan session gets the same arrangement as a D3D11 one: a D3D12
    // device of the layer's own on the application's adapter, found through
    // the LUID its physical device reports, with a high-priority queue that
    // all of synthesis runs on. Capability bit 64.
    if (state->graphics_binding == SessionGraphicsBinding::vulkan &&
        state->vulkan_support &&
        state->vulkan_binding.device != VK_NULL_HANDLE) {
        const HRESULT bridge_device_result =
            xrfg::create_d3d12_device_for_vulkan(
                state->vulkan_binding,
                state->d3d12_device.ReleaseAndGetAddressOf(),
                state->d3d12_queue.ReleaseAndGetAddressOf());
        if (SUCCEEDED(bridge_device_result)) {
            state->graphics_binding_capabilities |= 64ULL;
        } else {
            state->d3d12_device.Reset();
            state->d3d12_queue.Reset();
        }
    }
    // A queue of the layer's own for synthesis, so the GPU-side wait on the
    // optical flow fence does not sit in the middle of the application's
    // queue. Only for a native D3D12 application: a D3D11 one already runs
    // synthesis on the bridge queue created just above.
    if (state->graphics_binding == SessionGraphicsBinding::d3d12 &&
        state->d3d12_device && state->d3d12_queue) {
        D3D12_COMMAND_QUEUE_DESC synthesis_queue_description{};
        synthesis_queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        // Synthesis has a hard deadline the application's rendering does
        // not: its frame has a fixed slot on the presentation grid, and if
        // the output is not written by then the frame is lost. The game's own
        // frame can absorb a delay.
        synthesis_queue_description.Priority =
            D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
        synthesis_queue_description.NodeMask =
            state->d3d12_queue->GetDesc().NodeMask;
        if (FAILED(state->d3d12_device->CreateCommandQueue(
                &synthesis_queue_description,
                IID_PPV_ARGS(
                    state->d3d12_synthesis_queue.ReleaseAndGetAddressOf())))) {
            // Fail open: synthesis stays on the application's queue, which
            // is what every build before this one did.
            state->d3d12_synthesis_queue.Reset();
        } else {
            state->graphics_binding_capabilities |= 8ULL;
            // DCS Control (0038): capability 256, a queue per swapchain.
            // DCS Control (0057): 512 (the optical-flow jobs one at a time,
            // level 2) is gone.
            if (parallel_eye_synthesis != 0) {
                state->parallel_eye_synthesis = parallel_eye_synthesis;
                state->graphics_binding_capabilities |= 256ULL;
            }
        }
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::session_binding,
        static_cast<std::int64_t>(state->graphics_binding),
        static_cast<std::uint64_t>(binding_structure_type) |
            (state->graphics_binding_capabilities << 32),
        state->d3d11_device
            ? handle_value(state->d3d11_device.Get())
            : handle_value(state->d3d12_device.Get()),
        state->d3d11_context
            ? handle_value(state->d3d11_context.Get())
            : handle_value(state->d3d12_queue.Get()));

    try {
        {
            std::scoped_lock lock(g_state_mutex);
            g_sessions[created_session] = state;
        }
    } catch (const std::bad_alloc&) {
        dispatch->destroy_session(created_session);
        return XR_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        dispatch->destroy_session(created_session);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    *session = created_session;
    return result;
}

XrResult layer_destroy_session_impl(XrSession session) {
    const auto state = find_session(session);
    if (!state || state->dispatch->destroy_session == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    stop_continuous_presenter(state);
    state->fps_overlay.reset();
    for (const auto& swapchain_state : find_swapchains(state)) {
        std::scoped_lock call_lock(swapchain_state->call_mutex);
        drain_swapchain_gpu(swapchain_state);
        destroy_frame_generation_swapchains(swapchain_state);
    }
    drain_binding_queue(state.get());

    const XrResult result = state->dispatch->destroy_session(session);
    if (XR_SUCCEEDED(result)) {
        std::scoped_lock lock(g_state_mutex);
        for (auto iterator = g_swapchains.begin(); iterator != g_swapchains.end();) {
            if (iterator->second->session == state) {
                iterator = g_swapchains.erase(iterator);
            } else {
                ++iterator;
            }
        }
        g_sessions.erase(session);
    }
    return result;
}

void reset_frame_bookkeeping(const std::shared_ptr<SessionState>& state) {
    if (state->fps_overlay) state->fps_overlay->reset_metrics();
    {
        std::scoped_lock frame_call_lock(state->frame_call_mutex);
        state->application_wait_pending_begin = false;
        state->application_frame_in_progress = false;
        state->application_frame_has_overlapping_wait = false;
        state->pipelined_wait_streak = 0;
        state->pipelined_presenter_mode = false;
        state->pipelined_presenter_start_requested = false;
        state->steamvr_presenter_start_requested = false;
        state->runtime_frame_waited_unbegun = false;
        state->application_begin_needs_wait = false;
        state->split_frame_loop = false;
        state->application_end_thread_id = 0;
        state->last_inline_frame_state = XrFrameState{XR_TYPE_FRAME_STATE};
        state->last_inline_frame_state_valid = false;
        state->generation_steady_state_established = false;
    }
    state->frame_call_condition.notify_all();
    {
        std::scoped_lock presenter_lock(state->presenter_mutex);
        state->presenter_adopted_frame_state_valid = false;
        state->last_virtual_display_time = 0;
    }
    {
        std::scoped_lock lock(state->mutex);
        state->pending_frames.clear();
        state->previous_projection.reset();
        state->generation_resume_display_time = 0;
        state->generation_resume_wall_time = {};
        state->minimum_runtime_display_period = 0;
        state->steamvr_throttled_wait_streak = 0;
        state->unpaced_wait_streak = 0;
    }
}

void reset_swapchain_bookkeeping(const std::shared_ptr<SessionState>& session) noexcept {
    try {
        for (const auto& state : find_swapchains(session)) {
            std::scoped_lock call_lock(state->call_mutex);
            std::scoped_lock gpu_lock(session->gpu_mutex);
            std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
            std::shared_ptr<FrameGenerationSwapchainState> generation;
            {
                std::scoped_lock lock(state->mutex);
                // Neither xrBeginSession nor xrEndSession releases an image
                // at the runtime, so what the application has acquired and
                // waited stays acquired and waited across them; only the
                // history side starts over.
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
                history = state->d3d12_history;
                generation = state->frame_generation;
            }
            if (generation && generation->synthesizer) {
                static_cast<void>(generation->synthesizer->wait_for_idle());
            }
            if (history) {
                static_cast<void>(history->invalidate());
            }
            if (generation && generation->interop) {
                static_cast<void>(generation->interop->wait_for_idle());
            }
        }
    } catch (...) {
    }
}

XrResult layer_begin_session_impl(
    XrSession session,
    const XrSessionBeginInfo* begin_info) {
    const auto state = find_session(session);
    if (!state || state->dispatch->begin_session == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    const XrResult result = state->dispatch->begin_session(session, begin_info);
    if (XR_SUCCEEDED(result)) {
        reset_frame_bookkeeping(state);
        reset_swapchain_bookkeeping(state);
        // DCS VR Control (0008): the masks are per view of this
        // configuration; fetched again on first use.
        std::scoped_lock lock(state->visibility_mask_mutex);
        state->view_configuration = begin_info != nullptr
            ? begin_info->primaryViewConfigurationType
            : XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        state->visibility_mask_fetched_version = 0;
        state->visibility_mask_failures = 0;
    }
    return result;
}

XrResult layer_end_session_impl(XrSession session) {
    const auto state = find_session(session);
    if (!state || state->dispatch->end_session == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    stop_continuous_presenter(state);
    const XrResult result = state->dispatch->end_session(session);
    if (XR_SUCCEEDED(result)) {
        reset_frame_bookkeeping(state);
        reset_swapchain_bookkeeping(state);
    }
    return result;
}

// frameWaitInfo and frameBeginInfo are optional="true" in the OpenXR registry,
// so a null pointer is valid input that a runtime must accept, and only a
// non-null one carries a type worth checking. This matters wherever the layer
// answers a frame call itself instead of forwarding it: the pass-through path
// hands the pointer to the runtime, which accepts null, while the virtual wait
// and begin used in presenter and pipelined modes have to accept it too.
// Rejecting null there fails applications that pass it and only on the runtimes
// that promote a presenter -- Luke Ross's mods call xrWaitFrame(session, NULL,
// &state) and drop back to 2D on the XR_ERROR_VALIDATION_FAILURE.
template <typename Info>
[[nodiscard]] bool valid_optional_frame_info(
    const Info* info,
    XrStructureType expected) noexcept {
    return info == nullptr || info->type == expected;
}

// DCS Control (0048): an xrWaitFrame the layer returned, for the frame
// record of the frame that submits its display time. Only with
// frame_records on.
void note_frame_record_wait(
    SessionState& state, XrTime display_time, std::uint32_t frames) noexcept {
    const std::int64_t returned = frame_record_counter();
    auto& slot = state.frame_record_waits[
        state.frame_record_wait_next.fetch_add(1, std::memory_order_relaxed) %
        state.frame_record_waits.size()];
    // Unmatched while it is being rewritten.
    slot.display_time.store(0, std::memory_order_relaxed);
    slot.returned_qpc.store(returned, std::memory_order_relaxed);
    slot.frames.store(frames, std::memory_order_relaxed);
    slot.display_time.store(display_time, std::memory_order_release);
}

// DCS Control (0048): the frame record, at the application's xrEndFrame
// entry; see BridgeFlightOperation::frame. Only with frame_records on.
// Returns the frame index and the entry (QPC) for its frame_hold record.
std::pair<std::uint64_t, std::int64_t> log_frame_record(
    SessionState& state, const XrFrameEndInfo* end_info) noexcept {
    const std::int64_t entered = frame_record_counter();
    const std::uint64_t index =
        state.frame_record_count.fetch_add(1, std::memory_order_relaxed) + 1;
    state.frame_record_end.store(index, std::memory_order_relaxed);
    state.frame_record_end_qpc.store(entered, std::memory_order_relaxed);
    const std::int64_t previous =
        state.frame_record_last_qpc.exchange(entered, std::memory_order_relaxed);
    std::uint64_t span_us = 0;
    std::uint32_t cadence_frames = 0;
    bool wait_found = false;
    if (end_info != nullptr && end_info->displayTime != 0) {
        for (const auto& slot : state.frame_record_waits) {
            if (slot.display_time.load(std::memory_order_acquire) ==
                end_info->displayTime) {
                const std::int64_t returned =
                    slot.returned_qpc.load(std::memory_order_relaxed);
                cadence_frames = slot.frames.load(std::memory_order_relaxed);
                span_us = frame_record_microseconds(entered - returned);
                wait_found = returned != 0;
                break;
            }
        }
    }
    const bool generation_off =
        state.manual_control.stop_requested() || !state.menu_enabled.load();
    std::uint64_t cadence = cadence_frames != 0
        ? (cadence_frames & 0xFFU) | (1ULL << 8)
        : (state.frames_per_application_frame.load() & 0xFFU);
    cadence |= state.adaptive_active.load() ? (1ULL << 9) : 0;
    cadence |= generation_off ? (1ULL << 10) : 0;
    cadence |= wait_found ? (1ULL << 11) : 0;
    xrfg::bridge_flight_logger().timed_event(
        xrfg::BridgeFlightOperation::frame,
        static_cast<std::int64_t>(index),
        span_us,
        static_cast<std::uint64_t>(entered),
        previous != 0 ? frame_record_microseconds(entered - previous) : 0,
        cadence);
    return {index, entered};
}

// DCS Control (0048): the frame_hold record, written when the application's
// xrEndFrame returns, by whichever path; see BridgeFlightOperation::
// frame_hold. Made only with frame_records on.
struct FrameHoldRecord {
    std::uint64_t index{};
    std::int64_t entered{};
    std::int64_t pacing_ns{t_frame_hold_pacing_ns};
    std::int64_t fence_ns{xrfg::t_fence_wait_ns};
    FrameHoldRecord(std::uint64_t frame, std::int64_t entry) noexcept
        : index(frame), entered(entry) {}
    FrameHoldRecord(const FrameHoldRecord&) = delete;
    FrameHoldRecord& operator=(const FrameHoldRecord&) = delete;
    ~FrameHoldRecord() {
        const std::int64_t exited = frame_record_counter();
        const std::uint64_t total = frame_record_microseconds(exited - entered);
        const std::uint64_t pacing = std::min<std::uint64_t>(
            static_cast<std::uint64_t>(
                std::max<std::int64_t>(0, t_frame_hold_pacing_ns - pacing_ns)) / 1000,
            0xFFFFFFFFULL);
        const std::uint64_t fence = std::min<std::uint64_t>(
            static_cast<std::uint64_t>(
                std::max<std::int64_t>(0, xrfg::t_fence_wait_ns - fence_ns)) / 1000,
            0xFFFFFFFFULL);
        const std::uint64_t rest =
            total > pacing + fence ? total - pacing - fence : 0;
        xrfg::bridge_flight_logger().timed_event(
            xrfg::BridgeFlightOperation::frame_hold,
            static_cast<std::int64_t>(index),
            total,
            static_cast<std::uint64_t>(exited),
            pacing | (fence << 32),
            rest);
    }
};

XrResult layer_wait_frame_impl(
    XrSession session,
    const XrFrameWaitInfo* wait_info,
    XrFrameState* frame_state) {
    const auto state = find_session(session);
    if (!state || state->dispatch->wait_frame == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    std::unique_lock frame_call_lock(state->frame_call_mutex);
    state->frame_call_condition.wait(frame_call_lock, [&] {
        return !state->application_wait_pending_begin;
    });
    if (!state->split_frame_loop && state->application_end_thread_id != 0 &&
        state->application_end_thread_id != GetCurrentThreadId()) {
        state->split_frame_loop = true;
        // 600: the frame loop is split across threads. a the wait thread, b
        // the end thread, c the graphics binding - on D3D11 this is what
        // keeps the session inline (presenter_forbidden).
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            600,
            GetCurrentThreadId(),
            state->application_end_thread_id,
            static_cast<std::uint64_t>(state->graphics_binding));
    }
    XrResult result = XR_SUCCESS;
    const bool use_continuous_presenter = continuous_presenter_active(state);
    bool use_provisional_pipelined_wait = false;
    bool forwarded_application_wait = false;
    // DCS Control (0032): this frame's cadence under adaptive cadence (see
    // PendingApplicationFrame::frames); 0 outside it.
    std::uint32_t cadence_frames = 0;
    std::uint32_t cadence_told_periods = 0;
    std::int64_t cadence_resync_periods = 0; // DCS Control (0063)
    if (!use_continuous_presenter && state->application_frame_in_progress) {
        if (!state->application_frame_has_overlapping_wait) {
            state->application_frame_has_overlapping_wait = true;
            ++state->pipelined_wait_streak;
        }
        if (state->pipelined_wait_streak >= 2 &&
            state->last_inline_frame_state_valid &&
            !presenter_forbidden(*state)) {
            // The current runtime frame is still owned by the render thread,
            // so the transition cannot start its presenter until xrEndFrame
            // closes that boundary. Return the first virtual wait now and
            // preserve its timeline when the presenter starts at that end.
            state->pipelined_presenter_mode = true;
            state->pipelined_presenter_start_requested = true;
            use_provisional_pipelined_wait = true;
        }
    }
    if (use_continuous_presenter) {
        if (!valid_optional_frame_info(wait_info, XR_TYPE_FRAME_WAIT_INFO) ||
            frame_state == nullptr ||
            frame_state->type != XR_TYPE_FRAME_STATE) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        std::unique_lock presenter_lock(state->presenter_mutex);
        // Hold the application to the period it was handed. The layer submits
        // one pair per application frame and a pair costs two presenter
        // frames, so releasing on every presenter frame lets an application
        // that can render faster than half the display rate produce frames the
        // pairing has no room for.
        //
        // The hold itself is in xrEndFrame, not here. Two reasons, and the
        // first is fatal on its own: this function holds frame_call_mutex
        // across the wait, and xrEndFrame needs that mutex to enqueue
        // anything. Gate here and an application whose wait and end run on
        // different threads deadlocks on its first frame - the wait holds the
        // mutex until the presenter advances, the presenter is parked waiting
        // for composition, and the only call that could supply it is blocked
        // on the mutex. MSFS 2024 froze on entering VR exactly there.
        //
        // The second is that this is the wrong end of the frame. Held here the
        // application has not started rendering, so it wakes late and hands
        // its frame over at the end of the period with nothing left for
        // synthesis: on the Luke Ross mods that took the gap between queueing
        // synthesis and handing the synthetic over from 8.19 ms to 0.04 ms
        // against pixels needing 11.51 ms, so every synthetic reached the
        // compositor unrendered and was reprojected - indistinguishable from
        // the layer being off, with a flawless cadence in the log.
        state->presenter_condition.wait(presenter_lock, [&] {
            return state->presenter_frame_state_valid ||
                   XR_FAILED(state->presenter_failure) ||
                   state->presenter_stop_requested;
        });
        if (XR_FAILED(state->presenter_failure)) {
            return state->presenter_failure;
        }
        if (!state->presenter_frame_state_valid ||
            state->presenter_stop_requested) {
            return XR_ERROR_SESSION_NOT_RUNNING;
        }
        const bool generation_off =
            state->manual_control.stop_requested() || !state->menu_enabled;
        // DCS Control (0032): adaptive cadence. The frame's own cadence is
        // the controller's decision as it stands now (cadence_hold, 1, 2 or
        // 3): it is handed that many periods - of the display's own, the
        // smallest reported - and told a time that many later than the frame
        // before (below). Re-anchored whenever it starts again.
        const bool cadence = !generation_off && state->cadence_running.load();
        const std::uint32_t cadence_level = cadence ? state->cadence_hold.load() : 0;
        const XrDuration cadence_period = state->presenter_display_period > 0
            ? state->presenter_display_period
            : state->presenter_frame_state.predictedDisplayPeriod;
        if (!cadence) {
            state->cadence_told_base = 0;
            state->cadence_resync.reset(); // DCS Control (0059)
        }
        const XrDuration virtual_period = generation_off
            ? state->presenter_frame_state.predictedDisplayPeriod
            : cadence
            ? virtual_display_period(cadence_period, cadence_level)
            : virtual_display_period(
                state->presenter_frame_state.predictedDisplayPeriod,
                state->frames_per_application_frame);
        // The application's timeline is anchored to the runtime's own
        // prediction, one virtual period ahead of the frame the presenter is
        // about to submit.
        //
        // DCS VR Control: plus the display time correction, which is how
        // much later than that the application's real frames have actually
        // been landing - the queue in front of them and the application's
        // own pipelining - so the time it predicts its head pose for is the
        // time the frame is shown. Measured by the presenter on every real
        // frame it hands over; see display_time_corrector. Only this
        // timeline moves: every submission still goes to the runtime with
        // the runtime's own predicted time (continuous_presenter_main), and
        // the comparisons the layer makes between application display times
        // (the pairing lookup, the interpolation interval, the generation
        // quarantine) are between times on this one timeline. A synthetic
        // carries its real frame's render pose and FOV, as it always has.
        const XrDuration display_time_correction =
            state->display_time_correction_enabled
                ? static_cast<XrDuration>(
                      state->display_time_corrector.correction)
                : 0;
        // And counted from the frame the application was released at, while
        // that is still this pair's; see application_release_display_time.
        XrTime presenter_anchor =
            state->presenter_frame_state.predictedDisplayTime;
        // DCS Control (0032): for as long as that release's own hold lasts,
        // which under adaptive cadence is 1, 2 or 3 frames - with or without
        // the correction there: it is the estimate adaptive cadence's told
        // time is anchored on.
        if ((state->display_time_correction_enabled || cadence) &&
            state->application_release_display_time != 0 &&
            state->presenter_frame_serial >= state->application_release_serial &&
            state->presenter_frame_serial - state->application_release_serial <
                (cadence ? state->application_release_frames
                         : state->frames_per_application_frame.load())) {
            presenter_anchor = state->application_release_display_time;
        }
        const XrTime anchor = add_display_duration(
            add_display_duration(presenter_anchor, virtual_period),
            display_time_correction);
        // A second wait inside one presenter frame has to come back later than
        // the first, so the guard below steps off the last time served. That
        // step invents time the runtime never advanced, and the ceiling is
        // what stops it becoming a clock of its own: every period handed out
        // beyond the anchor is a period the application's prediction runs
        // ahead of the runtime's, and nothing ever gives it back.
        //
        // It is not a corner case. Whenever the layer fails open - no
        // projection layers in the submission, which is what a menu or a
        // loading screen looks like - the application is paced one frame per
        // presenter frame instead of one per pair, while still being handed a
        // doubled period on every one of them. Unbounded, that drifts a full
        // second per second: a captured session reached 637 s of lead,
        // predicting poses ten minutes into the future, and never generated
        // again once it got there, because the ratchet only turns one way.
        // With the ceiling the clock simply ticks at the rate the application
        // is actually being paced at, and re-anchors as soon as the pairing
        // comes back.
        const XrTime ceiling = add_display_duration(anchor, virtual_period);
        XrTime virtual_time = anchor;
        if (cadence) {
            // DCS Control (0032): the display time the frame before was told
            // (without the correction) plus this frame's periods, plus the
            // slots the presenter lost since and less what a frame queued
            // short of its cadence (cadence_slip): the queue is first in,
            // first out, so the frame's real frame lands exactly there,
            // whatever the mix of cadences. The estimate - the prediction at
            // the release plus its periods - where there is no frame before,
            // or the two drifted more than two periods apart (see
            // xrfg::latency::cadence_told_time). Not the guard and the
            // ceiling below: the drift bound is its own; the floor stands.
            cadence_frames = cadence_level;
            const XrTime estimate =
                add_display_duration(presenter_anchor, virtual_period);
            const std::int64_t slip = state->cadence_slip.exchange(0);
            // DCS Control (0059): the frames told before this one land off by
            // what the presenter lost or gained since, as designed: the
            // resync does not judge them.
            if (slip != 0) {
                state->cadence_resync.settle(static_cast<xrfg::latency::Nanoseconds>(
                    state->last_virtual_display_time));
            }
            const XrTime base = static_cast<XrTime>(xrfg::latency::cadence_told_time(
                static_cast<xrfg::latency::Nanoseconds>(state->cadence_told_base),
                cadence_frames,
                slip,
                static_cast<xrfg::latency::Nanoseconds>(estimate),
                static_cast<xrfg::latency::Nanoseconds>(cadence_period)));
            state->cadence_told_base = base;
            // DCS Control (0059): plus this level's resynchronised offset
            // (xrfg::latency::CadenceTimeResync), outside the base: the
            // base's own drift bound is against the presenter's estimate.
            // Signed: 1X's offset is negative (add_display_duration ignores
            // one); the floor below keeps the told time advancing.
            const XrDuration told_offset = display_time_correction +
                static_cast<XrDuration>(state->cadence_resync.offset_for(
                    cadence_frames,
                    static_cast<xrfg::latency::Nanoseconds>(cadence_period)));
            // DCS Control (0063): carried with the frame to its observe.
            cadence_resync_periods = state->cadence_resync.periods_for(cadence_frames);
            virtual_time = told_offset >= 0
                ? add_display_duration(base, told_offset)
                : base > -told_offset ? base + told_offset : 1;
        }
        if (!cadence && state->last_virtual_display_time != 0 &&
            virtual_time <= state->last_virtual_display_time) {
            virtual_time = add_display_duration(
                state->last_virtual_display_time,
                virtual_period);
        }
        if (!cadence && virtual_time > ceiling) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::virtual_clock_clamp,
                0,
                static_cast<std::uint64_t>(virtual_time - ceiling),
                static_cast<std::uint64_t>(ceiling),
                static_cast<std::uint64_t>(
                    state->presenter_frame_state.predictedDisplayTime));
            virtual_time = ceiling;
        }
        // The ceiling can land at or below the time already served, because
        // the anchor tracks a runtime prediction that does not advance by a
        // whole period every time it is read. Never hand the application a
        // display time that does not move: it is not something a caller has
        // to tolerate, and the runtime safeguards added in v0.2.1 read a
        // non-advancing time as a projection resource layout change and stop
        // generation for a second, which the fail-open pacing that follows
        // then reproduces on the next frame.
        //
        // A nanosecond is enough. The drift the ceiling exists to prevent
        // accumulates in whole periods - it reached 637 s of lead in a
        // captured session - so a floor measured in nanoseconds keeps the
        // sequence strictly increasing without giving the ratchet anything
        // to turn on.
        if (state->last_virtual_display_time != 0 &&
            virtual_time <= state->last_virtual_display_time) {
            virtual_time = state->last_virtual_display_time + 1;
        }
        // DCS Control (0032): the interval told, in whole periods, for the
        // second's record (more than the cadence: a late frame).
        if (cadence) {
            cadence_told_periods = state->last_virtual_display_time != 0 &&
                    cadence_period > 0
                ? static_cast<std::uint32_t>(std::min<XrDuration>(
                      (virtual_time - state->last_virtual_display_time +
                       cadence_period / 2) / cadence_period,
                      255))
                : cadence_frames;
        }
        state->last_virtual_display_time = virtual_time;
        frame_state->predictedDisplayTime = virtual_time;
        frame_state->predictedDisplayPeriod = virtual_period;
        frame_state->shouldRender = state->presenter_frame_state.shouldRender;
    } else if (use_provisional_pipelined_wait) {
        if (!valid_optional_frame_info(wait_info, XR_TYPE_FRAME_WAIT_INFO) ||
            frame_state == nullptr ||
            frame_state->type != XR_TYPE_FRAME_STATE) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        const XrDuration virtual_period = (state->manual_control.stop_requested() || !state->menu_enabled)
            ? state->last_inline_frame_state.predictedDisplayPeriod
            : virtual_display_period(
                state->last_inline_frame_state.predictedDisplayPeriod,
                state->frames_per_application_frame);
        const XrTime anchor = add_display_duration(
            state->last_inline_frame_state.predictedDisplayTime,
            virtual_period);
        // Same ceiling as the presenter path above, for the same reason: this
        // branch repeats for as long as the promotion takes, and each repeat
        // would otherwise push the application's timeline a period further
        // from the one the runtime is predicting on.
        const XrTime ceiling = add_display_duration(anchor, virtual_period);
        XrTime virtual_time = anchor;
        {
            std::scoped_lock presenter_lock(state->presenter_mutex);
            if (state->last_virtual_display_time != 0 &&
                virtual_time <= state->last_virtual_display_time) {
                virtual_time = add_display_duration(
                    state->last_virtual_display_time,
                    virtual_period);
            }
            if (virtual_time > ceiling) {
                virtual_time = ceiling;
            }
            // Same floor as the presenter path, for the same reason: a
            // display time that does not advance is not something a caller
            // has to tolerate.
            if (state->last_virtual_display_time != 0 &&
                virtual_time <= state->last_virtual_display_time) {
                virtual_time = state->last_virtual_display_time + 1;
            }
            state->last_virtual_display_time = virtual_time;
        }
        frame_state->predictedDisplayTime = virtual_time;
        frame_state->predictedDisplayPeriod = virtual_period;
        frame_state->shouldRender =
            state->last_inline_frame_state.shouldRender;
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            100,
            state->pipelined_wait_streak,
            static_cast<std::uint64_t>(virtual_time),
            static_cast<std::uint64_t>(virtual_period));
    } else {
        const auto application_wait_started = std::chrono::steady_clock::now();
        // Gated for the same reason begin, end and the swapchain calls are:
        // on a D3D11 session this is the runtime working on the application's
        // single immediate context, and a second thread inside it at the same
        // time is what kills the driver. See RuntimeEntry.
        result = with_runtime_entry_for_wait(state, [&] {
            return state->dispatch->wait_frame(session, wait_info, frame_state);
        });
        const auto application_wait_elapsed =
            std::chrono::steady_clock::now() - application_wait_started;
        if (XR_SUCCEEDED(result) && frame_state != nullptr) {
            state->last_inline_frame_state = *frame_state;
            state->last_inline_frame_state.next = nullptr;
            state->last_inline_frame_state_valid = true;
            state->last_application_wait_elapsed = application_wait_elapsed;
            forwarded_application_wait = true;
            state->runtime_frame_waited_unbegun = true;
        }
    }
    if (XR_SUCCEEDED(result) && frame_state != nullptr) {
        // The real frame's held-back copy goes out here, at frame start, so
        // it has the whole frame to complete in. Submitted later instead, its
        // hand-over lands on pixels still in flight and the interval before
        // the synthetic collapses inside one scanout. Submits and returns.
        static_cast<void>(flush_session_pending_copies(state));
        state->application_wait_pending_begin = true;
        std::scoped_lock lock(state->mutex);
        // Every runtime, not only SteamVR: the synthetic interpolation fraction
        // needs a display period wherever generation runs, and the promotion
        // that also reads this guards on the runtime itself. A runtime that
        // never reports one keeps the fixed midpoint.
        if (!use_continuous_presenter &&
            frame_state->predictedDisplayPeriod > 0 &&
            (state->minimum_runtime_display_period == 0 ||
             frame_state->predictedDisplayPeriod <
                 state->minimum_runtime_display_period)) {
            state->minimum_runtime_display_period =
                frame_state->predictedDisplayPeriod;
        }
        // The runtime's period can be a throttled one - SteamVR reports two
        // refreshes for an application it is throttling, and a session
        // throttled from its first frame never sees anything shorter. The
        // compositor's own refresh rate bounds it wherever it is known.
        if (!use_continuous_presenter && state->steamvr_delivery) {
            if (const auto scanout = state->steamvr_delivery->display_period();
                scanout && scanout->count() > 0 &&
                (state->minimum_runtime_display_period == 0 ||
                 scanout->count() < state->minimum_runtime_display_period)) {
                state->minimum_runtime_display_period = scanout->count();
            }
        }
        // A runtime that is pacing this application blocks the wait for most
        // of a display period. SteamVR returns in about 1.55 ms against
        // 11.11 ms, which is not pacing anything. Count the waits that came
        // back too quickly, on the same half-period line the throttle detector
        // uses in the other direction.
        if (forwarded_application_wait &&
            state->minimum_runtime_display_period > 0) {
            const auto elapsed_nanoseconds =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    state->last_application_wait_elapsed).count();
            state->unpaced_wait_streak =
                elapsed_nanoseconds * 2 < state->minimum_runtime_display_period
                    ? state->unpaced_wait_streak + 1
                    : 0;
        }
        state->pending_frames.push_back({
            frame_state->predictedDisplayTime,
            frame_state->predictedDisplayPeriod,
            cadence_frames, // DCS Control (0032)
            cadence_told_periods,
            cadence_frames != 0,
            cadence_resync_periods, // DCS Control (0063)
        });
        constexpr std::size_t kMaximumPendingFrameRecords = 32;
        while (state->pending_frames.size() > kMaximumPendingFrameRecords) {
            state->pending_frames.pop_front();
        }
    }
    // DCS Control (0048): what the frame record of this frame needs.
    if (XR_SUCCEEDED(result) && frame_state != nullptr &&
        xrfg::bridge_flight_logger().frame_records()) {
        note_frame_record_wait(
            *state, frame_state->predictedDisplayTime, cadence_frames);
    }
    return result;
}

XrResult layer_begin_frame_impl(
    XrSession session,
    const XrFrameBeginInfo* begin_info) {
    const auto state = find_session(session);
    if (!state || state->dispatch->begin_frame == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }
    // DCS VR Control (0007): where this frame's own work starts; holds on
    // other threads before it delayed it (sample_application_throughput).
    state->application_begin_entered_ns.store(
        steady_nanoseconds(std::chrono::steady_clock::now()));
    std::unique_lock frame_call_lock(state->frame_call_mutex);
    XrResult result = XR_ERROR_RUNTIME_FAILURE;
    try {
        if (continuous_presenter_active(state)) {
            result = valid_optional_frame_info(
                    begin_info, XR_TYPE_FRAME_BEGIN_INFO)
                ? XR_SUCCESS
                : XR_ERROR_VALIDATION_FAILURE;
        } else if (state->pipelined_presenter_mode) {
            result = XR_ERROR_RUNTIME_FAILURE;
        } else {
            XrResult replacement_wait = XR_SUCCESS;
            if (state->application_begin_needs_wait) {
                // The inline cycle begun the frame this application's wait
                // returned; take it another before its begin, on its own
                // thread. See application_begin_needs_wait.
                state->application_begin_needs_wait = false;
                XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
                XrFrameState replacement{XR_TYPE_FRAME_STATE};
                const auto wait_token = xrfg::bridge_flight_logger().begin(
                    xrfg::BridgeFlightOperation::internal_wait_frame,
                    handle_value(session));
                replacement_wait = with_runtime_entry_for_wait(state, [&] {
                    return state->dispatch->wait_frame(
                        session, &wait_info, &replacement);
                });
                xrfg::bridge_flight_logger().end(
                    wait_token,
                    xrfg::BridgeFlightOperation::internal_wait_frame,
                    replacement_wait,
                    static_cast<std::uint64_t>(replacement.predictedDisplayTime),
                    static_cast<std::uint64_t>(replacement.predictedDisplayPeriod),
                    replacement.shouldRender);
                if (XR_SUCCEEDED(replacement_wait)) {
                    state->last_inline_frame_state = replacement;
                    state->last_inline_frame_state.next = nullptr;
                    state->last_inline_frame_state_valid = true;
                }
            }
            result = XR_FAILED(replacement_wait)
                ? replacement_wait
                : with_runtime_entry(state, [&] {
                      return state->dispatch->begin_frame(session, begin_info);
                  });
            if (XR_SUCCEEDED(result)) {
                state->runtime_frame_waited_unbegun = false;
            }
        }
    } catch (...) {
        if (state->application_wait_pending_begin) {
            state->application_wait_pending_begin = false;
            frame_call_lock.unlock();
            state->frame_call_condition.notify_all();
        }
        throw;
    }
    if (XR_SUCCEEDED(result)) {
        state->application_frame_in_progress = true;
        state->application_frame_has_overlapping_wait = false;
    }
    if (state->application_wait_pending_begin) {
        state->application_wait_pending_begin = false;
        frame_call_lock.unlock();
        state->frame_call_condition.notify_all();
    }
    return result;
}

XrResult layer_create_swapchain_impl(
    XrSession session,
    const XrSwapchainCreateInfo* create_info,
    XrSwapchain* swapchain) {
    const auto state = find_session(session);
    if (!state || state->dispatch->create_swapchain == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    if (create_info == nullptr || swapchain == nullptr) {
        return state->dispatch->create_swapchain(session, create_info, swapchain);
    }

    PresenterResourceLifetimeGuard presenter_guard(state);
    const bool active_color_reconfiguration =
        state->generation_steady_state_established &&
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
        (create_info->usageFlags &
         XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0;
    // Bridged and multisampled: the runtime gets a single-sample swapchain
    // and the application a multisampled texture of its own, resolved at
    // release (D3D11BridgePath::resolve). Every path below sees the
    // single-sample create info, which is what the runtime's images are.
    XrSwapchainCreateInfo bridged_create_info{};
    const XrSwapchainCreateInfo* runtime_create_info = create_info;
    if (state->d3d11_bridge && create_info->sampleCount > 1) {
        bridged_create_info = *create_info;
        bridged_create_info.sampleCount = 1;
        runtime_create_info = &bridged_create_info;
    }
    auto swapchain_state = std::make_shared<SwapchainState>(state, *runtime_create_info);
    XrSwapchain created_swapchain = XR_NULL_HANDLE;
    const XrResult result = state->dispatch->create_swapchain(
        session,
        runtime_create_info,
        &created_swapchain);
    if (XR_FAILED(result)) {
        // The application losing a swapchain of its own is the shape a layer
        // that overspends the runtime's budget takes from the outside, and
        // without this record the log ends at the last creation that worked.
        // A negative result distinguishes it from the create-info records
        // below, which carry a field index there.
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::swapchain_create,
            result,
            0,
            (static_cast<std::uint64_t>(create_info->width) << 32) |
                create_info->height,
            static_cast<std::uint64_t>(create_info->usageFlags));
        return result;
    }
    swapchain_state->handle = created_swapchain;

    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::swapchain_create,
        0,
        handle_value(created_swapchain),
        static_cast<std::uint64_t>(create_info->createFlags),
        static_cast<std::uint64_t>(create_info->usageFlags));
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::swapchain_create,
        1,
        handle_value(created_swapchain),
        (static_cast<std::uint64_t>(create_info->width) << 32) |
            create_info->height,
        (static_cast<std::uint64_t>(create_info->arraySize) << 32) |
            create_info->sampleCount);
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::swapchain_create,
        2,
        handle_value(created_swapchain),
        static_cast<std::uint64_t>(create_info->format),
        (static_cast<std::uint64_t>(create_info->faceCount) << 32) |
            create_info->mipCount);

    try {
        {
            std::scoped_lock lock(g_state_mutex);
            g_swapchains[created_swapchain] = swapchain_state;
        }
    } catch (const std::bad_alloc&) {
        state->dispatch->destroy_swapchain(created_swapchain);
        return XR_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        state->dispatch->destroy_swapchain(created_swapchain);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    if (state->d3d11_bridge) {
        // Bridge it now, while the runtime's images can be enumerated
        // without the application seeing D3D12 ones: the application's
        // enumeration is answered from the bridge. A shape the bridge cannot
        // share fails the creation, which the application sees as a
        // swapchain it could not create.
        std::uint32_t runtime_count = 0;
        std::vector<XrSwapchainImageD3D12KHR> runtime_images;
        XrResult bridge_result = state->dispatch->enumerate_swapchain_images(
            created_swapchain, 0, &runtime_count, nullptr);
        if (XR_SUCCEEDED(bridge_result) && runtime_count > 0) {
            runtime_images.assign(
                runtime_count,
                XrSwapchainImageD3D12KHR{XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
            bridge_result = state->dispatch->enumerate_swapchain_images(
                created_swapchain, runtime_count, &runtime_count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(runtime_images.data()));
        }
        HRESULT shared_result = E_FAIL;
        std::uint32_t failure_stage = 0;
        auto bridge = std::make_shared<xrfg::D3D11BridgeSwapchain>();
        if (XR_SUCCEEDED(bridge_result) && runtime_count > 0) {
            std::vector<ID3D12Resource*> resources;
            for (const XrSwapchainImageD3D12KHR& image : runtime_images) {
                resources.push_back(image.texture);
            }
            xrfg::D3D11BridgeSwapchainDescription requested{};
            requested.requested_format =
                static_cast<DXGI_FORMAT>(create_info->format);
            requested.requested_sample_count = create_info->sampleCount;
            requested.unordered_access =
                (create_info->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) != 0;
            requested.depth_stencil =
                (create_info->usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
            shared_result = bridge->initialize(
                state->d3d11_bridge->device.Get(),
                state->d3d11_bridge->context.Get(),
                state->d3d12_device.Get(),
                state->d3d12_queue.Get(),
                resources,
                requested,
                &failure_stage);
        }
        if (XR_FAILED(bridge_result) || FAILED(shared_result)) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                XR_FAILED(bridge_result)
                    ? static_cast<std::int64_t>(bridge_result)
                    : static_cast<std::int64_t>(shared_result),
                handle_value(created_swapchain),
                failure_stage,
                static_cast<std::uint64_t>(create_info->format));
            {
                std::scoped_lock lock(g_state_mutex);
                g_swapchains.erase(created_swapchain);
            }
            state->dispatch->destroy_swapchain(created_swapchain);
            return XR_ERROR_RUNTIME_FAILURE;
        }
        // 2: bridged. b the image count and, in the high half, the path
        // (D3D11BridgePath); c the requested format and, in the high half,
        // the format the shared textures took from the runtime's images.
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::d3d11_bridge,
            2,
            handle_value(created_swapchain),
            (static_cast<std::uint64_t>(bridge->path()) << 32) | runtime_count,
            (static_cast<std::uint64_t>(bridge->shared_format()) << 32) |
                static_cast<std::uint64_t>(static_cast<std::uint32_t>(create_info->format)));
        // DCS VR Control (0008): a colour swapchain on a path that copies
        // becomes lazy (SwapchainState::lazy): the runtime swapchain made
        // above served to learn the shape of its images and goes now; the
        // application is given the layer's own handle.
        const bool lazy_candidate = state->lazy_runtime_swapchains &&
            bridge->path() != xrfg::D3D11BridgePath::depth_private &&
            (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
            (create_info->usageFlags &
             XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0 &&
            (create_info->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) == 0 &&
            create_info->faceCount == 1;
        if (lazy_candidate) {
            const XrSwapchain own_handle = reinterpret_cast<XrSwapchain>(
                reinterpret_cast<std::uintptr_t>(swapchain_state.get()) | 1U);
            HRESULT lazy_result = E_FAIL;
            bool registered = false;
            try {
                std::scoped_lock lock(g_state_mutex);
                if (g_swapchains.find(own_handle) == g_swapchains.end()) {
                    g_swapchains[own_handle] = swapchain_state;
                    registered = true;
                }
            } catch (...) {
            }
            if (registered) {
                lazy_result = bridge->make_virtual(0);
                if (FAILED(lazy_result)) {
                    std::scoped_lock lock(g_state_mutex);
                    g_swapchains.erase(own_handle);
                }
            }
            if (SUCCEEDED(lazy_result)) {
                {
                    std::scoped_lock lock(g_state_mutex);
                    g_swapchains.erase(created_swapchain);
                }
                // The bridge holds no runtime image any more.
                runtime_images.clear();
                static_cast<void>(state->dispatch->destroy_swapchain(created_swapchain));
                swapchain_state->lazy.active = true;
                swapchain_state->lazy.history_in_place =
                    xrfg::implicit_layer::read_history_in_place(current_layer_directory());
                swapchain_state->handle = own_handle;
                state->lazy_swapchain_count.fetch_add(1, std::memory_order_acq_rel);
                // 8: lazy. a the application's handle, b the images it sees
                // and, in the high half, the runtime's image count; c the
                // runtime swapchain made to learn their shape, now gone.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    8,
                    handle_value(own_handle),
                    (static_cast<std::uint64_t>(runtime_count) << 32) |
                        bridge->image_count(),
                    handle_value(created_swapchain));
                created_swapchain = own_handle;
            } else {
                // 8 with a failure as the result: the swapchain keeps its
                // runtime swapchain. a the runtime's handle.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    static_cast<std::int64_t>(lazy_result),
                    handle_value(created_swapchain),
                    8,
                    0);
            }
        }
        if (bridge->path() == xrfg::D3D11BridgePath::depth_private) {
            state->has_private_depth_swapchain.store(true, std::memory_order_release);
        } else {
            // DCS VR Control (0008): see SessionState::bridged_swapchains.
            std::scoped_lock bridged_lock(state->bridged_swapchains_mutex);
            SessionState::BridgedSwapchainEntry entry{created_swapchain, bridge};
            if (swapchain_state->lazy.active) {
                entry.lazy = true;
                entry.lazy_state = swapchain_state;
            }
            state->bridged_swapchains.push_back(std::move(entry));
            state->bridged_copy_swapchains.store(
                static_cast<std::uint32_t>(state->bridged_swapchains.size()),
                std::memory_order_release);
        }
        std::scoped_lock lock(swapchain_state->mutex);
        swapchain_state->bridge = std::move(bridge);
    }
    *swapchain = created_swapchain;
    if (active_color_reconfiguration) {
        schedule_generation_quarantine(
            state,
            GenerationQuarantineReason::swapchain_created,
            handle_value(created_swapchain));
    }
    return result;
}

XrResult layer_destroy_swapchain_impl(XrSwapchain swapchain) {
    const auto state = find_swapchain(swapchain);
    if (!state || state->session->dispatch->destroy_swapchain == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    PresenterResourceLifetimeGuard presenter_guard(state->session);
    const bool active_color_reconfiguration =
        state->session->generation_steady_state_established &&
        (state->create_info.usageFlags &
         XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
        (state->create_info.usageFlags &
         XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0;
    if (active_color_reconfiguration) {
        // Drop the pair and the retained repeat - the repeat's composition
        // names this swapchain - but do not hold generation off for the
        // structural quarantine's full second.
        //
        // The wall-clock deadline was covering a race that lazy arming has
        // since removed. The lines below drain this swapchain's GPU work and
        // destroy its private swapchains synchronously, under the call lock
        // and with the presenter held by the guard above, so nothing queued
        // names anything being torn down by the time this returns. What the
        // deadline additionally prevented was the layer arming the
        // replacement swapchains the moment they were enumerated, mid
        // reconfiguration; generation resources are now taken when a
        // projection layer first names a swapchain, so the application
        // decides when the replacement is ready and the layer cannot run
        // ahead of it.
        //
        // It is not free to keep. MSFS 2024 recreates its swapchains on world
        // and settings transitions - four times in 96 s in one capture - and
        // each one cost almost exactly a second of generation: the
        // replacements were enumerated within 40 ms and armed 1.07 s later,
        // the delay being the deadline and nothing else. Every other
        // quarantine reason is unchanged.
        clear_generation_continuity(state->session);
        {
            std::scoped_lock presenter_lock(state->session->presenter_mutex);
            state->session->presenter_last_frame.reset();
            state->session->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        }
        state->session->generation_steady_state_established = false;
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::continuity_reset,
            static_cast<std::int64_t>(
                GenerationQuarantineReason::swapchain_destroyed),
            handle_value(state->session->handle),
            handle_value(swapchain),
            0);
    }
    std::scoped_lock call_lock(state->call_mutex);
    drain_swapchain_gpu(state);
    destroy_frame_generation_swapchains(state);
    {
        // The runtime's images go with the swapchain; the shared textures
        // the application rendered into go with the bridge, after the drain.
        std::scoped_lock lock(state->mutex);
        state->bridge.reset();
    }
    {
        // DCS VR Control (0008): see SessionState::bridged_swapchains.
        auto& session = *state->session;
        std::scoped_lock bridged_lock(session.bridged_swapchains_mutex);
        auto& entries = session.bridged_swapchains;
        entries.erase(
            std::remove_if(entries.begin(), entries.end(),
                [&](const SessionState::BridgedSwapchainEntry& entry) {
                    return entry.handle == swapchain;
                }),
            entries.end());
        session.bridged_copy_swapchains.store(
            static_cast<std::uint32_t>(entries.size()), std::memory_order_release);
    }
    if (state->lazy.active) {
        // DCS VR Control (0008): the application's handle is the layer's
        // own; the runtime swapchain behind it, if one is made now, goes.
        XrSwapchain runtime = XR_NULL_HANDLE;
        {
            std::scoped_lock lazy_lock(state->lazy_mutex);
            runtime = state->lazy.runtime;
            state->lazy.runtime = XR_NULL_HANDLE;
            state->lazy.runtime_images.clear();
            state->lazy.unwaited = false;
        }
        if (runtime != XR_NULL_HANDLE) {
            static_cast<void>(state->session->dispatch->destroy_swapchain(runtime));
        }
        state->session->lazy_swapchain_count.fetch_sub(1, std::memory_order_acq_rel);
        std::scoped_lock lock(g_state_mutex);
        g_swapchains.erase(swapchain);
        return XR_SUCCESS;
    }
    const XrResult result = state->session->dispatch->destroy_swapchain(swapchain);
    if (XR_SUCCEEDED(result)) {
        std::scoped_lock lock(g_state_mutex);
        g_swapchains.erase(swapchain);
    }
    return result;
}

XrResult layer_enumerate_swapchain_images_impl(
    XrSwapchain swapchain,
    std::uint32_t image_capacity_input,
    std::uint32_t* image_count_output,
    XrSwapchainImageBaseHeader* images) {
    const auto state = find_swapchain(swapchain);
    if (!state || state->session->dispatch->enumerate_swapchain_images == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    // Resource/context creation must observe one applied menu configuration,
    // and no presenter-owned composition may retain the resources while an
    // application replaces them during a resize/reconfigure transaction.
    PresenterResourceLifetimeGuard presenter_guard(state->session);
    std::scoped_lock call_lock(state->call_mutex);
    std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
    {
        std::scoped_lock lock(state->mutex);
        bridge = state->bridge;
    }
    std::vector<ID3D12Resource*> bridged_resources;
    XrResult result = XR_SUCCESS;
    if (bridge) {
        // The application gets the bridge's D3D11 textures, never the
        // runtime's D3D12 images; the D3D12 bookkeeping below sees the
        // shared textures, which is what history captures from.
        const auto d3d11_views = bridge->d3d11_images();
        const auto count = static_cast<std::uint32_t>(d3d11_views.size());
        if (image_count_output == nullptr) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        *image_count_output = count;
        if (image_capacity_input == 0 || images == nullptr) {
            return XR_SUCCESS;
        }
        if (image_capacity_input < count) {
            return XR_ERROR_SIZE_INSUFFICIENT;
        }
        auto* d3d11_images = reinterpret_cast<XrSwapchainImageD3D11KHR*>(images);
        for (std::uint32_t index = 0; index < count; ++index) {
            if (d3d11_images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR) {
                return XR_ERROR_VALIDATION_FAILURE;
            }
            d3d11_images[index].texture = d3d11_views[index];
        }
        const auto shared = bridge->shared_images();
        bridged_resources.assign(shared.begin(), shared.end());
    } else {
        result = state->session->dispatch->enumerate_swapchain_images(
            swapchain,
            image_capacity_input,
            image_count_output,
            images);
        if (XR_FAILED(result) || image_count_output == nullptr || images == nullptr || image_capacity_input == 0) {
            return result;
        }
    }

    try {
        if (state->session->graphics_binding == SessionGraphicsBinding::d3d11) {
            if (*image_count_output == 0 ||
                image_capacity_input < *image_count_output) {
                log_swapchain_eligibility(
                    state,
                    SwapchainEligibilityReason::incomplete_enumeration,
                    image_capacity_input,
                    *image_count_output);
                return result;
            }
            const std::uint32_t count = *image_count_output;
            std::vector<ID3D11Texture2D*> resources(count);
            auto* d3d11_images =
                reinterpret_cast<XrSwapchainImageD3D11KHR*>(images);
            for (std::uint32_t index = 0; index < count; ++index) {
                if (d3d11_images[index].type !=
                        XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR ||
                    d3d11_images[index].texture == nullptr) {
                    log_swapchain_eligibility(
                        state,
                        SwapchainEligibilityReason::invalid_d3d11_image,
                        index,
                        static_cast<std::uint64_t>(d3d11_images[index].type));
                    return result;
                }
                resources[index] = d3d11_images[index].texture;
                D3D11_TEXTURE2D_DESC description{};
                d3d11_images[index].texture->GetDesc(&description);
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::swapchain_image,
                    static_cast<std::int64_t>(description.Format),
                    handle_value(state->handle),
                    handle_value(d3d11_images[index].texture),
                    (static_cast<std::uint64_t>(description.BindFlags) << 32) |
                        description.MiscFlags);
            }

            bool has_generation = false;
            bool resources_changed = false;
            {
                std::scoped_lock lock(state->mutex);
                resources_changed = !state->enumerated_d3d11_images.empty() &&
                    (state->enumerated_d3d11_images.size() != resources.size() ||
                     !std::equal(
                         state->enumerated_d3d11_images.begin(),
                         state->enumerated_d3d11_images.end(),
                         resources.begin(),
                         [](const auto& stored, ID3D11Texture2D* current) {
                             return stored.Get() == current;
                         }));
            }
            if (resources_changed) {
                schedule_generation_quarantine(
                    state->session,
                    GenerationQuarantineReason::d3d11_images_changed,
                    handle_value(state->handle));
                drain_swapchain_gpu(state);
                destroy_frame_generation_swapchains(state);
                std::shared_ptr<xrfg::D3D12SwapchainHistory> retired_history;
                {
                    std::scoped_lock lock(state->mutex);
                    retired_history = std::move(state->d3d12_history);
                    state->last_released_capture.reset();
                    state->last_released_motion_vectors.reset();
                }
                retired_history.reset();
            }
            {
                std::scoped_lock lock(state->mutex);
                state->enumerated_d3d11_images.clear();
                for (auto* resource : resources) state->enumerated_d3d11_images.emplace_back(resource);
                has_generation = static_cast<bool>(state->frame_generation);
            }
            SwapchainEligibilityReason eligibility_reason =
                SwapchainEligibilityReason::ready;
            std::uint64_t eligibility_detail = count;
            // Same deferral as the D3D12 path below, and for the same reason:
            // an interop swapchain costs the session three runtime swapchains
            // and an application's UI surfaces are indistinguishable from its
            // stereo views here. The D3D12 path can rebuild its images from
            // the history ring when it arms; this one has to keep them.
            const bool static_image =
                (state->create_info.createFlags &
                 XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
            if (!has_generation && !state->generation_declined &&
                !state->session->generation_budget_exhausted.load(
                    std::memory_order_acquire)) {
                if (static_image) {
                    eligibility_reason =
                        SwapchainEligibilityReason::static_image;
                    eligibility_detail = state->create_info.createFlags;
                } else if (state->create_info.faceCount != 1) {
                    eligibility_reason =
                        SwapchainEligibilityReason::unsupported_face_count;
                    eligibility_detail = state->create_info.faceCount;
                } else {
                    state->enumerated_image_count = count;
                    state->generation_eligible_pending = true;
                    eligibility_reason =
                        SwapchainEligibilityReason::awaiting_projection_use;
                }
            }
            log_swapchain_eligibility(
                state,
                has_generation ? SwapchainEligibilityReason::ready
                               : eligibility_reason,
                eligibility_detail,
                (static_cast<std::uint64_t>(count) << 32) |
                    state->create_info.arraySize);
            return result;
        }
        if (state->session->graphics_binding == SessionGraphicsBinding::vulkan) {
            if (*image_count_output == 0 ||
                image_capacity_input < *image_count_output) {
                log_swapchain_eligibility(
                    state,
                    SwapchainEligibilityReason::incomplete_enumeration,
                    image_capacity_input,
                    *image_count_output);
                return result;
            }
            const std::uint32_t count = *image_count_output;
            std::vector<VkImage> resources(count);
            auto* vulkan_images =
                reinterpret_cast<XrSwapchainImageVulkanKHR*>(images);
            for (std::uint32_t index = 0; index < count; ++index) {
                if (vulkan_images[index].type !=
                        XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR ||
                    vulkan_images[index].image == VK_NULL_HANDLE) {
                    log_swapchain_eligibility(
                        state,
                        SwapchainEligibilityReason::invalid_vulkan_image,
                        index,
                        static_cast<std::uint64_t>(vulkan_images[index].type));
                    return result;
                }
                resources[index] = vulkan_images[index].image;
                // A Vulkan image cannot be asked for its description; the
                // create info stands in for it.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::swapchain_image,
                    state->create_info.format,
                    handle_value(state->handle),
                    static_cast<std::uint64_t>(
                        reinterpret_cast<std::uintptr_t>(vulkan_images[index].image)),
                    state->create_info.usageFlags);
            }

            bool has_generation = false;
            bool resources_changed = false;
            {
                std::scoped_lock lock(state->mutex);
                resources_changed = !state->enumerated_vulkan_images.empty() &&
                    (state->enumerated_vulkan_images.size() != resources.size() ||
                     !std::equal(
                         state->enumerated_vulkan_images.begin(),
                         state->enumerated_vulkan_images.end(),
                         resources.begin()));
            }
            if (resources_changed) {
                schedule_generation_quarantine(
                    state->session,
                    GenerationQuarantineReason::vulkan_images_changed,
                    handle_value(state->handle));
                drain_swapchain_gpu(state);
                destroy_frame_generation_swapchains(state);
                std::shared_ptr<xrfg::D3D12SwapchainHistory> retired_history;
                {
                    std::scoped_lock lock(state->mutex);
                    retired_history = std::move(state->d3d12_history);
                    state->last_released_capture.reset();
                    state->last_released_motion_vectors.reset();
                }
                retired_history.reset();
                state->generation_declined = false;
            }
            {
                std::scoped_lock lock(state->mutex);
                state->enumerated_vulkan_images = resources;
                has_generation = static_cast<bool>(state->frame_generation);
            }
            SwapchainEligibilityReason eligibility_reason =
                SwapchainEligibilityReason::ready;
            std::uint64_t eligibility_detail = count;
            // Deferred to first projection use, as the D3D11 path is.
            const bool static_image =
                (state->create_info.createFlags &
                 XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
            if (!has_generation && !state->generation_declined &&
                !state->session->generation_budget_exhausted.load(
                    std::memory_order_acquire)) {
                if (!state->session->vulkan_support) {
                    eligibility_reason =
                        SwapchainEligibilityReason::vulkan_support_off;
                } else if (static_image) {
                    eligibility_reason =
                        SwapchainEligibilityReason::static_image;
                    eligibility_detail = state->create_info.createFlags;
                } else if (state->create_info.faceCount != 1) {
                    eligibility_reason =
                        SwapchainEligibilityReason::unsupported_face_count;
                    eligibility_detail = state->create_info.faceCount;
                } else if (state->session->d3d12_device.Get() == nullptr ||
                           state->session->d3d12_queue.Get() == nullptr) {
                    eligibility_reason =
                        SwapchainEligibilityReason::no_d3d12_binding;
                } else if (xrfg::dxgi_format_for_vulkan(static_cast<VkFormat>(
                               state->create_info.format)) ==
                           DXGI_FORMAT_UNKNOWN) {
                    eligibility_reason =
                        SwapchainEligibilityReason::unsupported_vulkan_format;
                    eligibility_detail =
                        static_cast<std::uint64_t>(state->create_info.format);
                } else {
                    state->enumerated_image_count = count;
                    state->generation_eligible_pending = true;
                    eligibility_reason =
                        SwapchainEligibilityReason::awaiting_projection_use;
                }
            }
            log_swapchain_eligibility(
                state,
                has_generation ? SwapchainEligibilityReason::ready
                               : eligibility_reason,
                eligibility_detail,
                (static_cast<std::uint64_t>(count) << 32) |
                    state->create_info.arraySize);
            return result;
        }
        if (state->session->d3d12_device.Get() == nullptr ||
            state->session->d3d12_queue.Get() == nullptr) {
            log_swapchain_eligibility(
                state, SwapchainEligibilityReason::no_d3d12_binding);
            return result;
        }
        if (*image_count_output == 0 || image_capacity_input < *image_count_output) {
            log_swapchain_eligibility(
                state,
                SwapchainEligibilityReason::incomplete_enumeration,
                image_capacity_input,
                *image_count_output);
            return result;
        }
        const std::uint32_t count = *image_count_output;

        std::vector<ID3D12Resource*> resources(count);
        auto* d3d12_images = reinterpret_cast<XrSwapchainImageD3D12KHR*>(images);
        if (bridge) {
            resources = bridged_resources;
        }
        for (std::uint32_t index = 0; index < count && !bridge; ++index) {
            if (d3d12_images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR ||
                d3d12_images[index].texture == nullptr) {
                log_swapchain_eligibility(
                    state,
                    SwapchainEligibilityReason::invalid_d3d12_image,
                    index,
                    static_cast<std::uint64_t>(d3d12_images[index].type));
                return result;
            }
            resources[index] = d3d12_images[index].texture;
        }
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        bool resources_changed = false;
        bool first_enumeration = false;
        {
            std::scoped_lock lock(state->mutex);
            history = state->d3d12_history;
            first_enumeration = state->enumerated_d3d12_images.empty();
            resources_changed = !state->enumerated_d3d12_images.empty() &&
                (state->enumerated_d3d12_images.size() != resources.size() ||
                 !std::equal(
                     state->enumerated_d3d12_images.begin(),
                     state->enumerated_d3d12_images.end(),
                     resources.begin(),
                     [](const auto& stored, ID3D12Resource* current) {
                         return stored.Get() == current;
                     }));
            state->enumerated_d3d12_images.clear();
            for (auto* resource : resources) state->enumerated_d3d12_images.emplace_back(resource);
        }
        if (resources_changed) {
            schedule_generation_quarantine(
                state->session,
                GenerationQuarantineReason::d3d12_images_changed,
                handle_value(state->handle));
        }
        // DCS VR Control (0006): no history is made here any more - it is
        // taken when the swapchain first arms (ensure_swapchain_history), so
        // a swapchain no projection layer names never holds one. The same
        // images enumerated again keep whatever the swapchain has, armed or
        // not, and an earlier refusal with them.
        const bool reused_history = !first_enumeration && !resources_changed &&
            (!history || history->initialized());
        if (!reused_history) {
            history.reset();
        }
        const auto release_state = required_release_state(*state);
        const bool protected_content =
            (state->create_info.createFlags & XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
        if (!reused_history) {
            drain_swapchain_gpu(state);
            destroy_frame_generation_swapchains(state);
            std::shared_ptr<xrfg::D3D12SwapchainHistory> retired_history;
            {
                std::scoped_lock lock(state->mutex);
                retired_history = std::move(state->d3d12_history);
                state->d3d12_history = history;
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
            }
            retired_history.reset();
            // The images themselves changed, so an earlier refusal says
            // nothing about this set.
            state->generation_declined = false;
        }
        state->enumerated_image_count = count;

        bool has_generation = false;
        {
            std::scoped_lock lock(state->mutex);
            has_generation = static_cast<bool>(state->frame_generation);
        }
        SwapchainEligibilityReason eligibility_reason =
            SwapchainEligibilityReason::ready;
        std::uint64_t eligibility_detail = count;
        if (!release_state) {
            eligibility_reason =
                SwapchainEligibilityReason::ambiguous_attachment_usage;
            eligibility_detail = state->create_info.usageFlags;
        } else if (protected_content) {
            eligibility_reason = SwapchainEligibilityReason::protected_content;
            eligibility_detail = state->create_info.createFlags;
        } else if (*release_state == D3D12_RESOURCE_STATE_DEPTH_WRITE) {
            eligibility_reason = SwapchainEligibilityReason::depth_only;
            eligibility_detail = state->create_info.usageFlags;
        }
        // Generation costs three runtime swapchains here and a runtime caps how
        // many one session may hold at all. Nothing about a colour swapchain
        // says whether the application will submit it as a projection view or
        // as a UI quad it composites once, so spending the budget now spends it
        // on both -- and the application, still creating its own swapchains,
        // is the one that finds the ceiling. Record the swapchain as a
        // candidate and let the first xrEndFrame that names it decide.
        //
        // What the create info alone settles is still settled here. A static
        // image and a face count above one can never carry generation, so
        // deferring them would put a candidacy in the log that is never
        // resolved in place of the true reason, and leave an arming attempt to
        // discover at the first frame what was knowable at creation.
        const bool static_image =
            (state->create_info.createFlags &
             XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
        if (release_state == D3D12_RESOURCE_STATE_RENDER_TARGET &&
            !protected_content &&
            !has_generation && !state->generation_declined &&
            !state->session->generation_budget_exhausted.load(
                std::memory_order_acquire)) {
            if (static_image) {
                eligibility_reason = SwapchainEligibilityReason::static_image;
                eligibility_detail = state->create_info.createFlags;
            } else if (state->create_info.faceCount != 1) {
                eligibility_reason =
                    SwapchainEligibilityReason::unsupported_face_count;
                eligibility_detail = state->create_info.faceCount;
            } else {
                state->generation_eligible_pending = true;
                eligibility_reason =
                    SwapchainEligibilityReason::awaiting_projection_use;
            }
        }

        log_swapchain_eligibility(
            state,
            has_generation ? SwapchainEligibilityReason::ready
                           : eligibility_reason,
            eligibility_detail,
            (static_cast<std::uint64_t>(count) << 32) |
                state->create_info.arraySize);

    } catch (...) {
        log_swapchain_eligibility(
            state, SwapchainEligibilityReason::exception);
    }
    return result;
}

// DCS VR Control (0008): xrAcquireSwapchainImage on a lazy swapchain. The
// next image in turn that the application does not hold already - and, with
// the history read in place, that synthesis does not hold either
// (D3D12SwapchainHistory::source_leased) and that is not the image released
// last while its capture is still to be paired. In the steady state the
// image in turn is always free (a frame's synthesis has let go of the image
// two frames back by the time the application wants it again); if none is,
// the synthesis is asked to let go of the one it keeps for its next pair
// (retire_previous: the next frame primes rather than pairs), and only if
// that cannot free one either is an image handed out regardless (logged as
// d3d11_bridge result=14, b the image). Caller holds call_mutex.
[[nodiscard]] XrResult acquire_lazy_image(
    SwapchainState& state,
    const XrSwapchainImageAcquireInfo* acquire_info,
    std::uint32_t* index) noexcept {
    try {
        if (index == nullptr ||
            (acquire_info != nullptr &&
             acquire_info->type != XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO)) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
            std::shared_ptr<FrameGenerationSwapchainState> generation;
            // DCS Control (0042): the image handed out regardless while
            // synthesis still holds it, and the bridge that guards its writes.
            std::optional<std::uint32_t> still_read;
            std::shared_ptr<xrfg::D3D11BridgeSwapchain> still_read_bridge;
            {
                std::scoped_lock lock(state.mutex);
                const std::uint32_t count =
                    state.bridge ? state.bridge->image_count() : 0;
                if (count == 0 || state.acquired_indices.size() >= count) {
                    return XR_ERROR_CALL_ORDER_INVALID;
                }
                history = state.d3d12_history;
                const bool in_place = history && history->in_place();
                const auto held_by_application = [&](std::uint32_t candidate) {
                    return std::find(state.acquired_indices.begin(),
                               state.acquired_indices.end(), candidate) !=
                        state.acquired_indices.end();
                };
                const auto held_by_synthesis = [&](std::uint32_t candidate) {
                    return in_place && history->source_leased(candidate);
                };
                const auto pending_capture = [&](std::uint32_t candidate) {
                    return in_place && state.last_released_capture &&
                        state.last_released_capture->source_index == candidate;
                };
                std::optional<std::uint32_t> chosen;
                for (int strictness = 0; strictness < 2 && !chosen; ++strictness) {
                    for (std::uint32_t step = 0; step < count; ++step) {
                        const std::uint32_t candidate =
                            (state.lazy.next_acquire + step) % count;
                        if (held_by_application(candidate) ||
                            held_by_synthesis(candidate) ||
                            (strictness == 0 && pending_capture(candidate))) {
                            continue;
                        }
                        chosen = candidate;
                        break;
                    }
                }
                if (!chosen && attempt == 2) {
                    // Nothing synthesis could let go of: the image in turn,
                    // whatever holds it.
                    for (std::uint32_t step = 0; step < count && !chosen; ++step) {
                        const std::uint32_t candidate =
                            (state.lazy.next_acquire + step) % count;
                        if (!held_by_application(candidate)) {
                            chosen = candidate;
                        }
                    }
                    if (chosen && held_by_synthesis(*chosen)) {
                        still_read = chosen;
                        still_read_bridge = state.bridge;
                        generation = state.frame_generation;
                    } else if (chosen) {
                        xrfg::bridge_flight_logger().event(
                            xrfg::BridgeFlightOperation::d3d11_bridge,
                            14,
                            handle_value(state.handle),
                            *chosen,
                            0);
                    }
                }
                if (chosen) {
                    if (pending_capture(*chosen)) {
                        // Its capture is about to be written over.
                        state.last_released_capture.reset();
                        state.last_released_motion_vectors.reset();
                    }
                    state.acquired_indices.push_back(*chosen);
                    state.lazy.next_acquire = (*chosen + 1) % count;
                    *index = *chosen;
                    if (!still_read) {
                        return XR_SUCCESS;
                    }
                } else {
                    generation = state.frame_generation;
                }
            }
            if (still_read) {
                // DCS Control (0042): synthesis could not let go of it
                // (retire_previous failed), so its reads were never recorded
                // against the texture: the application's next write of it
                // waits for everything synthesis has submitted instead. c of
                // the record: 1 recorded, 2 no such fence (the device is
                // failing; handed out as before).
                std::uint64_t recorded = 2;
                if (generation && generation->synthesizer && still_read_bridge) {
                    Microsoft::WRL::ComPtr<ID3D12Fence> reads_fence;
                    std::uint64_t reads_value = 0;
                    HRESULT reads = E_FAIL;
                    {
                        std::scoped_lock gpu_lock(state.session->gpu_mutex);
                        reads = generation->synthesizer->submitted_reads_fence(
                            reads_fence.GetAddressOf(), &reads_value);
                    }
                    if (reads == S_OK && reads_fence) {
                        still_read_bridge->note_external_read(
                            *still_read, reads_fence.Get(), reads_value);
                        recorded = 1;
                    } else if (reads == S_FALSE) {
                        recorded = 1; // nothing submitted: nothing to wait for
                    }
                }
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    14,
                    handle_value(state.handle),
                    *still_read,
                    recorded);
                return XR_SUCCESS;
            }
            // Ask the synthesis to let go of the image it keeps; the next
            // frame then primes (clear_generation_continuity, which this
            // swapchain's call lock keeps from being called here).
            if (generation && generation->synthesizer) {
                {
                    std::scoped_lock session_lock(state.session->mutex);
                    state.session->previous_projection.reset();
                }
                std::scoped_lock gpu_lock(state.session->gpu_mutex);
                static_cast<void>(generation->synthesizer->retire_previous());
            }
        }
        return XR_ERROR_CALL_ORDER_INVALID;
    } catch (const std::bad_alloc&) {
        return XR_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult layer_acquire_swapchain_image_impl(
    XrSwapchain swapchain,
    const XrSwapchainImageAcquireInfo* acquire_info,
    std::uint32_t* index) {
    const auto state = find_swapchain(swapchain);
    if (!state || state->session->dispatch->acquire_swapchain_image == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    std::scoped_lock call_lock(state->call_mutex);
    if (state->lazy.active) {
        // DCS VR Control (0008): a lazy swapchain's images are the bridge's
        // shared textures, handed out here in turn.
        return acquire_lazy_image(*state, acquire_info, index);
    }
    const XrResult result = with_runtime_entry(state->session.get(), [&] {
        return state->session->dispatch->acquire_swapchain_image(
            swapchain, acquire_info, index);
    });
    if (XR_SUCCEEDED(result) && index != nullptr) {
        std::scoped_lock lock(state->mutex);
        if (state->ownership_tracking_valid) {
            try {
                state->acquired_indices.push_back(*index);
            } catch (...) {
                state->acquired_indices.clear();
                state->waited_count = 0;
                state->last_released_index.reset();
                state->last_released_capture.reset();
                state->ownership_tracking_valid = false;
            }
        }
    }
    return result;
}

XrResult layer_wait_swapchain_image_impl(
    XrSwapchain swapchain,
    const XrSwapchainImageWaitInfo* wait_info) {
    const auto state = find_swapchain(swapchain);
    if (!state || state->session->dispatch->wait_swapchain_image == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    std::scoped_lock call_lock(state->call_mutex);
    if (state->lazy.active) {
        // DCS VR Control (0008): nothing of the runtime's to wait for; the
        // application's context waits, on the GPU, for the layer's reads.
        if (wait_info == nullptr || wait_info->type != XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        std::scoped_lock lock(state->mutex);
        if (state->waited_count >= state->acquired_indices.size()) {
            return XR_ERROR_CALL_ORDER_INVALID;
        }
        const std::uint32_t waited_index =
            state->acquired_indices[state->waited_count];
        if (state->bridge) {
            static_cast<void>(state->bridge->before_write(waited_index));
        }
        ++state->waited_count;
        return XR_SUCCESS;
    }
    const XrResult result = with_runtime_entry(state->session.get(), [&] {
        return state->session->dispatch->wait_swapchain_image(
            swapchain, wait_info);
    });
    if (result == XR_SUCCESS || result == XR_SESSION_LOSS_PENDING) {
        // The runtime made the image safe to write on the binding queue;
        // the application writes it on its own.
        carry_reacquire_to_application(state->session.get());
        std::scoped_lock lock(state->mutex);
        if (state->ownership_tracking_valid &&
            state->waited_count < state->acquired_indices.size()) {
            const std::uint32_t waited_index =
                state->acquired_indices[state->waited_count];
            if (state->bridge) {
                // Bridged: the application is about to render into the
                // shared texture, and the layer's queue may still be
                // reading it.
                static_cast<void>(state->bridge->before_write(waited_index));
            }
            ++state->waited_count;
        }
    }
    return result;
}

XrResult layer_release_swapchain_image_impl(
    XrSwapchain swapchain,
    const XrSwapchainImageReleaseInfo* release_info) {
    const auto state = find_swapchain(swapchain);
    if (!state || state->session->dispatch->release_swapchain_image == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }

    std::scoped_lock call_lock(state->call_mutex);
    std::optional<std::uint32_t> candidate_index;
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
    std::shared_ptr<xrfg::SwapchainInterop> interop;
    std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
    {
        std::scoped_lock lock(state->mutex);
        bridge = state->bridge;
        if (state->ownership_tracking_valid && state->waited_count > 0 &&
            !state->acquired_indices.empty()) {
            candidate_index = state->acquired_indices.front();
            history = state->d3d12_history;
            if (state->frame_generation) {
                interop = state->frame_generation->interop;
            }
        }
    }
    // DCS VR Control (0008): a lazy swapchain has no runtime to refuse a
    // release out of order; it is refused here, before anything is queued.
    if (state->lazy.active && !candidate_index) {
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    std::unique_lock<std::mutex> gpu_lock;
    if (state->session->manual_control.stop_requested() || !state->session->menu_enabled) {
        // Preserve the application's acquire/wait/release bookkeeping, but
        // stop recording new bridge history after the manual arm is revoked.
        history.reset();
        interop.reset();
    }
    // Bridged: the application's rendering goes to the runtime's image now,
    // whatever generation does with it afterwards. A failed copy is logged
    // and the release still goes down, so the runtime shows its last content
    // rather than the session failing.
    //
    // A swapchain no frame has named for a while (D3D11BridgeSwapchain::
    // release returns S_FALSE: DCS's quad-view swapchains behind Quad Views)
    // is neither copied nor captured: generation only ever runs on swapchains
    // a projection layer names, and nothing ordered the layer's queue after
    // the application's rendering. Its last_released_capture is left empty
    // below, so a frame that names it again cannot generate from history
    // older than its release; note_bridged_submissions restarts continuity
    // when it comes back.
    if (bridge && candidate_index) {
        const HRESULT copy_result = bridge->release(*candidate_index);
        if (copy_result == S_FALSE) {
            history.reset();
            interop.reset();
        }
        if (FAILED(copy_result)) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                3,
                handle_value(state->handle),
                *candidate_index,
                static_cast<std::uint64_t>(static_cast<std::uint32_t>(copy_result)));
        }
    }
    if (candidate_index && history) {
        gpu_lock = std::unique_lock<std::mutex>(state->session->gpu_mutex);
    }

    std::optional<xrfg::D3D12HistoryCaptureTicket> pending_capture;
    std::shared_ptr<const xrfg::DlssMotionVectorSet> pending_motion_vectors;
    if (candidate_index && history) {
        if (state->session->dlss_motion_vectors) {
            std::scoped_lock lock(state->mutex);
            if (*candidate_index < state->enumerated_d3d12_images.size()) {
                pending_motion_vectors = xrfg::resolve_dlss_motion_vectors(
                    state->enumerated_d3d12_images[*candidate_index].Get(),
                    state->session->d3d12_queue.Get());
            }
        }
        xrfg::D3D12HistoryCaptureTicket ticket{};
        HRESULT capture_result = S_OK;
        if (interop) {
            const auto interop_token = xrfg::bridge_flight_logger().begin(
                xrfg::BridgeFlightOperation::d3d11_capture,
                handle_value(state->handle),
                *candidate_index,
                0);
            capture_result = interop->prepare_capture(*candidate_index);
            xrfg::bridge_flight_logger().end(
                interop_token,
                xrfg::BridgeFlightOperation::d3d11_capture,
                capture_result,
                handle_value(state->handle),
                *candidate_index,
                0);
        }
        if (SUCCEEDED(capture_result)) {
            capture_result = history->capture(*candidate_index, &ticket);
        }
        if (SUCCEEDED(capture_result) && interop) {
            const HRESULT finish_result = interop->finish_capture();
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_capture,
                finish_result,
                handle_value(state->handle),
                *candidate_index,
                1);
            capture_result = finish_result;
        }
        if (SUCCEEDED(capture_result)) {
            pending_capture = ticket;
        } else if (ticket.serial != 0) {
            history->discard(ticket);
        }
    }
    if (bridge && candidate_index) {
        // Every read of the shared texture this frame - the copy and the
        // capture - is queued; the next acquire of this image waits for it.
        static_cast<void>(bridge->mark_read(*candidate_index));
    }

    // Where the application's queue stands with this image rendered, for the
    // binding queue to wait on before a frame that names it goes down.
    mark_application_release(state->session.get());
    XrResult result = XR_ERROR_RUNTIME_FAILURE;
    try {
        // DCS VR Control (0008): a lazy swapchain's release ends here.
        result = state->lazy.active
            ? XR_SUCCESS
            : with_runtime_entry(state->session.get(), [&] {
                  return state->session->dispatch->release_swapchain_image(
                      swapchain, release_info);
              });
    } catch (...) {
        if (pending_capture && history) {
            history->discard(*pending_capture);
        }
        throw;
    }

    if (XR_SUCCEEDED(result)) {
        bool commit_capture = false;
        {
            std::scoped_lock lock(state->mutex);
            if (state->ownership_tracking_valid && state->waited_count > 0 &&
                !state->acquired_indices.empty()) {
                const std::uint32_t released_index = state->acquired_indices.front();
                state->acquired_indices.pop_front();
                --state->waited_count;
                state->last_released_index = released_index;
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
                commit_capture = pending_capture &&
                                 pending_capture->source_index == released_index;
            } else if (state->ownership_tracking_valid) {
                // A release the runtime accepted with nothing waited here:
                // the mirror has diverged and nothing can say which image
                // went out, so it stops guessing.
                state->acquired_indices.clear();
                state->waited_count = 0;
                state->last_released_index.reset();
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
                state->ownership_tracking_valid = false;
            }
        }

        if (pending_capture && history) {
            const bool committed =
                commit_capture && SUCCEEDED(history->commit(*pending_capture));
            if (committed) {
                std::scoped_lock lock(state->mutex);
                state->last_released_capture = pending_capture;
                state->last_released_motion_vectors = pending_motion_vectors;
            } else {
                history->discard(*pending_capture);
                std::scoped_lock lock(state->mutex);
                state->last_released_capture.reset();
                state->last_released_motion_vectors.reset();
            }
        }
    } else if (pending_capture && history) {
        history->discard(*pending_capture);
    }
    return result;
}

// DCS VR Control (0008): the session's visibility masks, fetched from the
// runtime when its version moved (or never was): per view of the stereo
// configuration, the visible triangle mesh as tangents, pushed outwards from
// the view's centre by kVisibilityMaskMargin so that a pixel the lens shows
// at the very edge - or one the compositor's filter reaches from there - is
// always drawn. A view the runtime gives no mesh for keeps none (its whole
// image is drawn). Logged as visibility_mask result=2. Returns the version
// the masks are at.
constexpr float kVisibilityMaskMargin = 1.03F;
constexpr std::uint32_t kVisibilityMaskAttempts = 3;

std::uint32_t refresh_visibility_masks(SessionState& session) noexcept {
    try {
        const auto& dispatch = session.dispatch;
        const std::uint32_t version =
            dispatch->visibility_mask_version.load(std::memory_order_acquire);
        std::scoped_lock lock(session.visibility_mask_mutex);
        if (session.visibility_mask_fetched_version == version) {
            return version;
        }
        for (auto& mask : session.visibility_masks) {
            mask.clear();
        }
        if (dispatch->get_visibility_mask == nullptr ||
            session.view_configuration != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) {
            session.visibility_mask_fetched_version = version;
            session.visibility_mask_failures = 0;
            return version;
        }
        bool complete = true;
        for (std::uint32_t view = 0; view < session.visibility_masks.size(); ++view) {
            XrVisibilityMaskKHR mask{XR_TYPE_VISIBILITY_MASK_KHR};
            XrResult result = dispatch->get_visibility_mask(
                session.handle, session.view_configuration, view,
                XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR, &mask);
            std::vector<XrVector2f> vertices;
            std::vector<std::uint32_t> indices;
            if (XR_SUCCEEDED(result) && mask.vertexCountOutput > 0 &&
                mask.indexCountOutput >= 3) {
                vertices.resize(mask.vertexCountOutput);
                indices.resize(mask.indexCountOutput);
                mask.vertexCapacityInput = mask.vertexCountOutput;
                mask.vertices = vertices.data();
                mask.indexCapacityInput = mask.indexCountOutput;
                mask.indices = indices.data();
                result = dispatch->get_visibility_mask(
                    session.handle, session.view_configuration, view,
                    XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR, &mask);
            } else if (XR_SUCCEEDED(result)) {
                result = XR_ERROR_RUNTIME_FAILURE;
            }
            std::vector<float>& output = session.visibility_masks[view];
            double area = 0.0;
            float min_x = 0.0F, max_x = 0.0F, min_y = 0.0F, max_y = 0.0F;
            if (XR_SUCCEEDED(result)) {
                const std::size_t usable = (std::min<std::size_t>(
                    mask.indexCountOutput, indices.size()) / 3U) * 3U;
                output.reserve(usable * 2U);
                bool first = true;
                for (std::size_t index = 0; index < usable; ++index) {
                    if (indices[index] >= vertices.size()) {
                        output.clear();
                        break;
                    }
                    const XrVector2f vertex = vertices[indices[index]];
                    const float x = vertex.x * kVisibilityMaskMargin;
                    const float y = vertex.y * kVisibilityMaskMargin;
                    output.push_back(x);
                    output.push_back(y);
                    min_x = first ? x : std::min(min_x, x);
                    max_x = first ? x : std::max(max_x, x);
                    min_y = first ? y : std::min(min_y, y);
                    max_y = first ? y : std::max(max_y, y);
                    first = false;
                }
                for (std::size_t vertex = 0; vertex + 5 < output.size(); vertex += 6) {
                    area += 0.5 * std::fabs(
                        (static_cast<double>(output[vertex + 2]) - output[vertex]) *
                            (static_cast<double>(output[vertex + 5]) - output[vertex + 1]) -
                        (static_cast<double>(output[vertex + 4]) - output[vertex]) *
                            (static_cast<double>(output[vertex + 3]) - output[vertex + 1]));
                }
            }
            complete = complete && XR_SUCCEEDED(result);
            const double rectangle =
                static_cast<double>(max_x - min_x) * static_cast<double>(max_y - min_y);
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::visibility_mask,
                XR_SUCCEEDED(result) ? 2 : static_cast<std::int64_t>(result),
                view,
                output.size() / 6U,
                rectangle > 0.0
                    ? static_cast<std::uint64_t>(std::min(1000.0, 1000.0 * area / rectangle))
                    : 0U);
        }
        // DCS Control (0016): latch the version only once both views were
        // fetched (or the attempts ran out); until then 0 keeps the
        // generation's masks as they were and the next frame tries again.
        if (!complete && ++session.visibility_mask_failures < kVisibilityMaskAttempts) {
            return 0;
        }
        session.visibility_mask_failures = 0;
        session.visibility_mask_fetched_version = version;
        return version;
    } catch (...) {
        return 0;
    }
}

struct ProjectionLayerCopy {
    std::uint32_t layer_index{};
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::vector<XrCompositionLayerProjectionView> views;
};

using OwnedCompositionLayer = std::variant<
    XrCompositionLayerQuad,
    XrCompositionLayerCubeKHR,
    XrCompositionLayerCylinderKHR,
    XrCompositionLayerEquirectKHR,
    XrCompositionLayerEquirect2KHR,
    XrCompositionLayerPassthroughFB,
    XrCompositionLayerPassthroughHTC,
    XrCompositionLayerPassthroughANDROID>;

// ---------------------------------------------------------------------------
// DCS VR Control (0008): lazy bridged swapchains; see SwapchainState::lazy.
//
// Logged as d3d11_bridge records: 8 (at creation, see
// layer_create_swapchain_impl) the swapchain is lazy; 9 a runtime swapchain
// was made for one (a the application's handle, b the runtime's, c how many
// it has had); 10 it was given back (c the milliseconds since a frame last
// named the application's swapchain directly); 11 a catch-up made at the
// submission itself rather than at the application's xrEndFrame (b the
// runtime's handle, c its HRESULT: a safety net the call chain tests expect
// never to see); 12 none could be made (b the runtime's result), and the
// layers naming it went down without it.

// Makes the runtime swapchain of a lazy one. lazy_mutex held.
[[nodiscard]] bool create_lazy_runtime_locked(SwapchainState& state) noexcept {
    try {
        // DCS Control (0050): timed (slow_step result=2).
        const auto step_started = std::chrono::steady_clock::now();
        SessionState& session = *state.session;
        const auto& dispatch = session.dispatch;
        XrSwapchain handle = XR_NULL_HANDLE;
        XrResult result = dispatch->create_swapchain(
            session.handle, &state.create_info, &handle);
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> images;
        if (XR_SUCCEEDED(result) && handle != XR_NULL_HANDLE) {
            std::uint32_t count = 0;
            result = dispatch->enumerate_swapchain_images(handle, 0, &count, nullptr);
            if (XR_SUCCEEDED(result) && count > 0) {
                std::vector<XrSwapchainImageD3D12KHR> enumerated(
                    count, XrSwapchainImageD3D12KHR{XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
                result = dispatch->enumerate_swapchain_images(
                    handle, count, &count,
                    reinterpret_cast<XrSwapchainImageBaseHeader*>(enumerated.data()));
                for (std::uint32_t index = 0;
                     XR_SUCCEEDED(result) && index < count; ++index) {
                    if (enumerated[index].texture == nullptr) {
                        result = XR_ERROR_RUNTIME_FAILURE;
                        break;
                    }
                    images.emplace_back(enumerated[index].texture);
                }
            } else if (XR_SUCCEEDED(result)) {
                result = XR_ERROR_RUNTIME_FAILURE;
            }
            if (XR_FAILED(result)) {
                images.clear();
                static_cast<void>(dispatch->destroy_swapchain(handle));
                handle = XR_NULL_HANDLE;
            }
        } else if (XR_SUCCEEDED(result)) {
            result = XR_ERROR_RUNTIME_FAILURE;
        }
        if (handle == XR_NULL_HANDLE) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                12,
                handle_value(state.handle),
                static_cast<std::uint64_t>(static_cast<std::int64_t>(result)),
                state.lazy.creations);
            log_slow_step(2, step_started, handle_value(state.handle), 1); // 0050
            return false;
        }
        state.lazy.runtime = handle;
        state.lazy.runtime_images = std::move(images);
        state.lazy.unwaited = false;
        state.lazy.released_any = false; // DCS Control (0042)
        ++state.lazy.creations;
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::d3d11_bridge,
            9,
            handle_value(state.handle),
            handle_value(handle),
            state.lazy.creations);
        log_slow_step(2, step_started, handle_value(state.handle), 0); // 0050
        return true;
    } catch (...) {
        return false;
    }
}

// The image the application released last into a runtime image of a lazy
// swapchain, making the runtime swapchain first if there is none: acquired
// and waited at the runtime, copied on the layer's queue behind the runtime's
// own wait (carry_reacquire_to_application), marked for the binding queue's
// join, released. Called on the application's thread before a frame naming
// the swapchain directly goes down (catch_up_bridged_copies), or as a last
// resort at the submission (resolve_lazy_handle). S_FALSE: a copy was queued
// and its release marked; S_OK: nothing was pending.
// DCS Control (0045): nothing pending, but a runtime swapchain none of whose
// images has been released (a copy whose release failed: the application
// released nothing newer since) is behind too: the image copied last goes
// into a runtime image again (D3D11BridgeSwapchain::copy_last_to), or the
// swapchain stayed out of every frame until the application released anew.
[[nodiscard]] HRESULT catch_up_lazy(
    SwapchainState& state,
    xrfg::D3D11BridgeSwapchain& bridge) noexcept {
    try {
        std::scoped_lock lazy_lock(state.lazy_mutex);
        state.lazy.last_used = std::chrono::steady_clock::now();
        const bool pending = bridge.has_pending_copy();
        if (!pending &&
            (state.lazy.runtime == XR_NULL_HANDLE || state.lazy.released_any ||
             !bridge.has_last_copy())) {
            return S_OK;
        }
        if (state.lazy.runtime == XR_NULL_HANDLE &&
            !create_lazy_runtime_locked(state)) {
            return E_FAIL;
        }
        SessionState& session = *state.session;
        const auto& dispatch = session.dispatch;
        const XrSwapchain runtime = state.lazy.runtime;
        std::uint32_t index = 0;
        if (state.lazy.unwaited) {
            index = state.lazy.unwaited_index;
        } else {
            XrSwapchainImageAcquireInfo acquire_info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            const XrResult acquire_result = with_runtime_entry(&session, [&] {
                return dispatch->acquire_swapchain_image(runtime, &acquire_info, &index);
            });
            if (XR_FAILED(acquire_result)) {
                return E_FAIL;
            }
        }
        // DCS Control (0016): bounded, on the application's thread. An image
        // whose wait did not succeed must not be released (the runtime would
        // refuse it, or worse); it stays acquired and is waited for next time.
        XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait_info.timeout = 100'000'000; // 100 ms
        const XrResult wait_result = with_runtime_entry(&session, [&] {
            return dispatch->wait_swapchain_image(runtime, &wait_info);
        });
        if (wait_result != XR_SUCCESS && wait_result != XR_SESSION_LOSS_PENDING) {
            state.lazy.unwaited = true;
            state.lazy.unwaited_index = index;
            return E_FAIL;
        }
        state.lazy.unwaited = false;
        HRESULT copied = E_FAIL;
        if (index < state.lazy.runtime_images.size()) {
            // Whatever the runtime queued on the binding queue to keep the
            // image safe to write holds the copy too.
            carry_reacquire_to_application(&session);
            copied = pending
                ? bridge.copy_pending_to(state.lazy.runtime_images[index].Get())
                : bridge.copy_last_to(state.lazy.runtime_images[index].Get());
            if (copied == S_FALSE) {
                mark_application_release(&session);
            }
        }
        XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        const XrResult release_result = with_runtime_entry(&session, [&] {
            return dispatch->release_swapchain_image(runtime, &release_info);
        });
        // DCS Control (0042): only a copied and released image makes the
        // runtime swapchain nameable.
        if (copied == S_FALSE && XR_SUCCEEDED(release_result)) {
            state.lazy.released_any = true;
        }
        return copied;
    } catch (...) {
        return E_FAIL;
    }
}

// A frame on its way down with every lazy swapchain it names replaced by its
// runtime swapchain, which is pinned (not given back) until this goes.
struct LazyTranslation {
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    std::vector<const XrCompositionLayerBaseHeader*> layers;
    std::deque<ProjectionLayerCopy> projections;
    std::deque<OwnedCompositionLayer> others;
    std::vector<std::shared_ptr<SwapchainState>> pinned;

    LazyTranslation() = default;
    LazyTranslation(const LazyTranslation&) = delete;
    LazyTranslation& operator=(const LazyTranslation&) = delete;
    ~LazyTranslation() {
        const auto now = std::chrono::steady_clock::now();
        for (const auto& state : pinned) {
            try {
                std::scoped_lock lazy_lock(state->lazy_mutex);
                if (state->lazy.pins > 0) {
                    --state->lazy.pins;
                }
                state->lazy.last_used = now;
            } catch (...) {
            }
        }
    }
};

[[nodiscard]] bool may_be_lazy_handle(XrSwapchain handle) noexcept {
    return (handle_value(handle) & 1U) != 0;
}

// What to name in place of `handle`: its runtime swapchain for a lazy one of
// this session (made and caught up here if the application's xrEndFrame did
// not, which it always should), the handle itself for any other, null when
// no runtime swapchain could be had. DCS Control (0016): `presenter_thread`
// never catches up - that reaches the bridge's hand-over on the
// application's D3D11 immediate context, which only the application's
// thread may use - and names the runtime swapchain as it is, if there is one.
[[nodiscard]] XrSwapchain resolve_lazy_handle(
    SessionState& session,
    XrSwapchain handle,
    LazyTranslation& storage,
    bool presenter_thread) {
    if (!may_be_lazy_handle(handle)) {
        return handle;
    }
    const auto swapchain_state = find_swapchain(handle);
    if (!swapchain_state || !swapchain_state->lazy.active ||
        swapchain_state->session.get() != &session) {
        return handle;
    }
    for (const auto& pinned : storage.pinned) {
        if (pinned == swapchain_state) {
            std::scoped_lock lazy_lock(pinned->lazy_mutex);
            return pinned->lazy.released_any ? pinned->lazy.runtime : XR_NULL_HANDLE;
        }
    }
    std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
    {
        std::scoped_lock lock(swapchain_state->mutex);
        bridge = swapchain_state->bridge;
    }
    bool behind = false;
    {
        std::scoped_lock lazy_lock(swapchain_state->lazy_mutex);
        // DCS Control (0045): never released, with an image to copy again,
        // is behind too (catch_up_lazy).
        behind = swapchain_state->lazy.runtime == XR_NULL_HANDLE ||
            (bridge && (bridge->has_pending_copy() ||
                        (!swapchain_state->lazy.released_any &&
                         bridge->has_last_copy())));
    }
    if (behind && bridge && !presenter_thread) {
        const HRESULT caught_up = catch_up_lazy(*swapchain_state, *bridge);
        XrSwapchain runtime = XR_NULL_HANDLE;
        {
            std::scoped_lock lazy_lock(swapchain_state->lazy_mutex);
            runtime = swapchain_state->lazy.runtime;
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::d3d11_bridge,
            11,
            handle_value(handle),
            handle_value(runtime),
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(caught_up)));
        if (caught_up == S_FALSE) {
            std::uint64_t value = 0;
            {
                std::scoped_lock join_lock(session.binding_join_mutex);
                value = session.app_release_counter;
            }
            join_runtime_queue_to_application(&session, value);
        }
    }
    std::scoped_lock lazy_lock(swapchain_state->lazy_mutex);
    // DCS Control (0042): nor while no image of it has been released (its
    // first catch-up's bounded wait ran out, or the copy failed).
    if (swapchain_state->lazy.runtime == XR_NULL_HANDLE ||
        !swapchain_state->lazy.released_any) {
        return XR_NULL_HANDLE;
    }
    ++swapchain_state->lazy.pins;
    swapchain_state->lazy.last_used = std::chrono::steady_clock::now();
    storage.pinned.push_back(swapchain_state);
    return swapchain_state->lazy.runtime;
}

// The swapchain a layer of a known type names, or null for a type that names
// none this layer knows of.
[[nodiscard]] XrSwapchain* layer_swapchain_field(XrCompositionLayerBaseHeader* layer) noexcept {
    switch (layer->type) {
        case XR_TYPE_COMPOSITION_LAYER_QUAD:
            return &reinterpret_cast<XrCompositionLayerQuad*>(layer)->subImage.swapchain;
        case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR:
            return &reinterpret_cast<XrCompositionLayerCylinderKHR*>(layer)->subImage.swapchain;
        case XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR:
            return &reinterpret_cast<XrCompositionLayerEquirectKHR*>(layer)->subImage.swapchain;
        case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR:
            return &reinterpret_cast<XrCompositionLayerEquirect2KHR*>(layer)->subImage.swapchain;
        case XR_TYPE_COMPOSITION_LAYER_CUBE_KHR:
            return &reinterpret_cast<XrCompositionLayerCubeKHR*>(layer)->swapchain;
        default:
            return nullptr;
    }
}

[[nodiscard]] bool layer_names_lazy_handle(const XrCompositionLayerBaseHeader* layer) noexcept {
    if (layer == nullptr) {
        return false;
    }
    if (layer->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
        const auto* projection =
            reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        for (std::uint32_t view = 0;
             projection->views != nullptr && view < projection->viewCount; ++view) {
            if (may_be_lazy_handle(projection->views[view].subImage.swapchain)) {
                return true;
            }
        }
        return false;
    }
    const XrSwapchain* field =
        layer_swapchain_field(const_cast<XrCompositionLayerBaseHeader*>(layer));
    return field != nullptr && may_be_lazy_handle(*field);
}

// Returns the end info to hand the runtime: `info` itself unless it names a
// lazy swapchain, otherwise a copy in `storage` naming the runtime
// swapchains instead. A layer whose lazy swapchain has no runtime swapchain
// (none could be made) is left out rather than handed to the runtime with a
// handle it never issued. Layers of types this layer does not know are
// forwarded as they came. `presenter_thread`: see resolve_lazy_handle.
[[nodiscard]] const XrFrameEndInfo* translate_lazy_swapchains(
    SessionState& session,
    const XrFrameEndInfo* info,
    LazyTranslation& storage,
    bool presenter_thread = false) noexcept {
    try {
        if (info == nullptr || info->layers == nullptr || info->layerCount == 0 ||
            session.lazy_swapchain_count.load(std::memory_order_acquire) == 0) {
            return info;
        }
        bool any = false;
        for (std::uint32_t index = 0; index < info->layerCount && !any; ++index) {
            any = layer_names_lazy_handle(info->layers[index]);
        }
        if (!any) {
            return info;
        }
        storage.info = *info;
        storage.layers.clear();
        for (std::uint32_t index = 0; index < info->layerCount; ++index) {
            const XrCompositionLayerBaseHeader* const layer = info->layers[index];
            if (!layer_names_lazy_handle(layer)) {
                storage.layers.push_back(layer);
                continue;
            }
            bool dropped = false;
            if (layer->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                const auto* projection =
                    reinterpret_cast<const XrCompositionLayerProjection*>(layer);
                ProjectionLayerCopy& copy = storage.projections.emplace_back();
                copy.layer_index = index;
                copy.layer = *projection;
                copy.views.assign(projection->views, projection->views + projection->viewCount);
                for (XrCompositionLayerProjectionView& view : copy.views) {
                    const XrSwapchain resolved =
                        resolve_lazy_handle(
                            session, view.subImage.swapchain, storage, presenter_thread);
                    dropped = dropped || resolved == XR_NULL_HANDLE;
                    view.subImage.swapchain = resolved;
                }
                copy.layer.views = copy.views.data();
                if (!dropped) {
                    storage.layers.push_back(
                        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&copy.layer));
                }
                continue;
            }
            OwnedCompositionLayer* owned = nullptr;
            switch (layer->type) {
                case XR_TYPE_COMPOSITION_LAYER_QUAD:
                    owned = &storage.others.emplace_back(
                        *reinterpret_cast<const XrCompositionLayerQuad*>(layer));
                    break;
                case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR:
                    owned = &storage.others.emplace_back(
                        *reinterpret_cast<const XrCompositionLayerCylinderKHR*>(layer));
                    break;
                case XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR:
                    owned = &storage.others.emplace_back(
                        *reinterpret_cast<const XrCompositionLayerEquirectKHR*>(layer));
                    break;
                case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR:
                    owned = &storage.others.emplace_back(
                        *reinterpret_cast<const XrCompositionLayerEquirect2KHR*>(layer));
                    break;
                case XR_TYPE_COMPOSITION_LAYER_CUBE_KHR:
                    owned = &storage.others.emplace_back(
                        *reinterpret_cast<const XrCompositionLayerCubeKHR*>(layer));
                    break;
                default:
                    break;
            }
            if (owned == nullptr) {
                storage.layers.push_back(layer);
                continue;
            }
            auto* header = std::visit(
                [](auto& value) {
                    return reinterpret_cast<XrCompositionLayerBaseHeader*>(&value);
                },
                *owned);
            XrSwapchain* field = layer_swapchain_field(header);
            const XrSwapchain resolved =
                resolve_lazy_handle(session, *field, storage, presenter_thread);
            if (resolved == XR_NULL_HANDLE) {
                continue;
            }
            *field = resolved;
            storage.layers.push_back(header);
        }
        storage.info.layerCount = static_cast<std::uint32_t>(storage.layers.size());
        storage.info.layers = storage.layers.empty() ? nullptr : storage.layers.data();
        return &storage.info;
    } catch (...) {
    }
    // DCS Control (0016): never forward the layer's own (odd) handles, which
    // the runtime did not issue: the frame without the layers naming them,
    // or without any layer if even that cannot be built.
    storage.info = *info;
    try {
        storage.layers.clear();
        for (std::uint32_t index = 0; index < info->layerCount; ++index) {
            if (!layer_names_lazy_handle(info->layers[index])) {
                storage.layers.push_back(info->layers[index]);
            }
        }
    } catch (...) {
        storage.layers.clear();
    }
    storage.info.layerCount = static_cast<std::uint32_t>(storage.layers.size());
    storage.info.layers = storage.layers.empty() ? nullptr : storage.layers.data();
    return &storage.info;
}

// A private image left acquired so that it is handed to the runtime by
// whoever hands its frame over, together with the join that has to precede
// that release on the application's queue. See prepare_frame_generation.
struct PendingPrivateRelease {
    // Keeps the slot the pointer below addresses alive.
    std::shared_ptr<FrameGenerationSwapchainState> generation;
    PrivateSwapchainState* image{};
    xrfg::D3D12FrameSynthesisTicket ticket{};
};

struct GeneratedFrameEndInfo {
    bool synthetic{};
    // The first of an application frame's submissions, when that is a
    // synthetic: the one the 3X release delay is judged on.
    bool leads_frame{};
    // DCS VR Control (0006): made while the 3X late-frame skip was on - the
    // frame's only synthetic, at the second synthetic's instant, whose slot
    // is the one after the re-presented first. See late_skip.
    bool skip_led{};
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    std::vector<ProjectionLayerCopy> projections;
    std::vector<OwnedCompositionLayer> composition_layers;
    std::vector<const XrCompositionLayerBaseHeader*> layer_pointers;
    // Synthesizers whose current copy is recorded but not yet submitted.
    // Only the synthetic half of a pair carries these: the copy must reach
    // the queue after this frame has been handed over and before the
    // current frame follows a display period later.
    struct PendingCurrentCopy {
        std::shared_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        // The value this pair's copy signals. Carried rather than looked up
        // at flush time: see D3D12FrameSynthesizer::flush_current_copy.
        std::uint64_t fence_value{};
    };
    std::vector<PendingCurrentCopy> pending_current_copies;
    // Private images this frame names that have not been released to the
    // runtime yet. Run and cleared by the presenter immediately before this
    // frame goes downstream, never again for a repeat of it.
    std::vector<PendingPrivateRelease> pending_releases;
    // Only the synthetic half of a pair in the deeper pipeline: one entry per
    // generated swapchain, each complete once that swapchain's output exists.
    // The presenter polls these and never waits on them.
    struct ReadyFence {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t value{};
    };
    std::vector<ReadyFence> synthetic_ready;
    // DCS VR Control (0004): a first synthetic in 3X off SteamVR; when it was
    // written and handed over, for the release delay's slack test.
    std::shared_ptr<LeadReadiness> lead_readiness;
    // As on PresenterSubmission, kept here as well so a repeat of this frame
    // can make the same join.
    std::uint64_t app_release_value{};
    // DCS Control (0050): the application frame whose capture wrote the
    // private images this frame names (SessionState::capture_epoch), 0 not
    // known.
    std::uint64_t capture_epoch{};
    // DCS Control (0059): its application frame's own cadence under adaptive
    // cadence (1X 1, 2 or 3), 0 outside it.
    std::uint32_t cadence_frames{};
    // DCS Control (0063): the resync offset its application frame was told
    // with (PendingApplicationFrame::resync_periods).
    std::int64_t cadence_resync_periods{};
};

// Whether every output a synthetic names has been written. A fence that
// reports the device lost reads as ready: holding cannot make it signal, and
// the frame should go down and fail where the runtime can see it.
[[nodiscard]] bool synthetic_output_ready(
    const GeneratedFrameEndInfo& frame) noexcept {
    for (const auto& ready : frame.synthetic_ready) {
        if (ready.fence == nullptr || ready.value == 0) {
            continue;
        }
        const std::uint64_t completed = ready.fence->GetCompletedValue();
        if (completed != std::numeric_limits<std::uint64_t>::max() &&
            completed < ready.value) {
            return false;
        }
    }
    return true;
}

// Joins the application's queue to synthesis and releases each image to the
// runtime, in that order: the runtime orders its use of a private image
// against the application's queue, so the join has to be on that queue ahead
// of the release. Clears the list so a frame never releases twice.
void run_private_releases(
    SessionState* session,
    std::vector<PendingPrivateRelease>& releases) noexcept {
    if (session != nullptr) {
        for (PendingPrivateRelease& pending : releases) {
            if (!pending.generation || pending.image == nullptr) {
                continue;
            }
            if (session->d3d12_synthesis_queue &&
                pending.generation->synthesizer) {
                static_cast<void>(
                    pending.generation->synthesizer->synchronize_consumer_queue(
                        runtime_queue(*session),
                        pending.ticket));
            }
            static_cast<void>(release_private_image(
                session, session->dispatch, *pending.image));
        }
    }
    releases.clear();
}

// Whatever was deferred for a frame and did not end up in a frame the
// presenter took is released when the frame call returns, on the application
// thread - which is exactly what every frame did before the handoff moved.
// Nothing reaches here on the path that works; this is for the ones that do
// not, so a failed build or a refused enqueue cannot leave an image acquired.
struct PrivateReleaseBatch {
    SessionState* session{};
    std::vector<PendingPrivateRelease> releases;
    PrivateReleaseBatch() = default;
    PrivateReleaseBatch(const PrivateReleaseBatch&) = delete;
    PrivateReleaseBatch& operator=(const PrivateReleaseBatch&) = delete;
    ~PrivateReleaseBatch() { run_private_releases(session, releases); }
    [[nodiscard]] std::vector<PendingPrivateRelease> take() noexcept {
        std::vector<PendingPrivateRelease> taken;
        taken.swap(releases);
        return taken;
    }
};

[[nodiscard]] std::optional<OwnedCompositionLayer>
copy_composition_layer_for_presenter(
    const XrCompositionLayerBaseHeader* source) {
    if (source == nullptr) {
        return std::nullopt;
    }

#define XRFG_COPY_COMPOSITION_LAYER(structure_type, structure_name)            \
    case structure_type: {                                                    \
        structure_name copy =                                                 \
            *reinterpret_cast<const structure_name*>(source);                 \
        copy.next = nullptr;                                                  \
        return OwnedCompositionLayer{copy};                                   \
    }
    switch (source->type) {
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_QUAD,
            XrCompositionLayerQuad)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_CUBE_KHR,
            XrCompositionLayerCubeKHR)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR,
            XrCompositionLayerCylinderKHR)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR,
            XrCompositionLayerEquirectKHR)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR,
            XrCompositionLayerEquirect2KHR)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB,
            XrCompositionLayerPassthroughFB)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_HTC,
            XrCompositionLayerPassthroughHTC)
        XRFG_COPY_COMPOSITION_LAYER(
            XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_ANDROID,
            XrCompositionLayerPassthroughANDROID)
        default:
            return std::nullopt;
    }
#undef XRFG_COPY_COMPOSITION_LAYER
}

[[nodiscard]] const XrCompositionLayerBaseHeader* composition_layer_header(
    OwnedCompositionLayer& layer) noexcept {
    return std::visit(
        [](auto& value) {
            return reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &value);
        },
        layer);
}

[[nodiscard]] std::shared_ptr<GeneratedFrameEndInfo>
make_presenter_owned_frame(GeneratedFrameEndInfo&& source) {
    if (source.info.next != nullptr || source.projections.empty() ||
        source.info.layerCount != source.layer_pointers.size()) {
        return nullptr;
    }

    auto output = std::make_shared<GeneratedFrameEndInfo>(std::move(source));
    std::vector<bool> projection_indices(output->layer_pointers.size(), false);
    for (ProjectionLayerCopy& projection : output->projections) {
        if (projection.layer_index >= output->layer_pointers.size() ||
            projection.views.empty() ||
            projection_indices[projection.layer_index]) {
            return nullptr;
        }
        projection_indices[projection.layer_index] = true;
        projection.layer.next = nullptr;
        for (XrCompositionLayerProjectionView& view : projection.views) {
            view.next = nullptr;
        }
        projection.layer.views = projection.views.data();
        output->layer_pointers[projection.layer_index] =
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &projection.layer);
    }

    output->composition_layers.reserve(
        output->layer_pointers.size() - output->projections.size());
    for (std::size_t index = 0; index < output->layer_pointers.size(); ++index) {
        if (projection_indices[index]) {
            continue;
        }
        auto layer = copy_composition_layer_for_presenter(
            output->layer_pointers[index]);
        if (!layer) {
            return nullptr;
        }
        output->composition_layers.push_back(std::move(*layer));
        output->layer_pointers[index] = composition_layer_header(
            output->composition_layers.back());
    }

    output->info.next = nullptr;
    output->info.layers = output->layer_pointers.data();
    return output;
}

// The period the application is handed: the display's, times the frames the
// layer submits for each of its own.
[[nodiscard]] XrDuration virtual_display_period(
    XrDuration period,
    std::uint32_t frames) noexcept {
    if (period <= 0 || frames == 0) {
        return period;
    }
    constexpr XrDuration maximum = std::numeric_limits<XrDuration>::max();
    return period > maximum / frames ? maximum : period * frames;
}

[[nodiscard]] XrTime add_display_duration(
    XrTime time,
    XrDuration duration) noexcept {
    if (duration <= 0) {
        return time;
    }
    constexpr XrTime maximum = std::numeric_limits<XrTime>::max();
    return time > maximum - duration ? maximum : time + duration;
}

void fail_pending_presenter_submissions_locked(
    SessionState& state,
    XrResult failure) noexcept {
    if (XR_FAILED(failure) && XR_SUCCEEDED(state.presenter_failure)) {
        state.presenter_failure = failure;
    }
    for (const auto& request : state.presenter_submissions) {
        request->result = failure;
        request->completed = true;
    }
    state.presenter_submissions.clear();
    state.outstanding_presenter_submissions = 0;
}

// Holds the presenter to one submission per display period.
//
// The layer submits two frames for every application frame and relies on
// xrWaitFrame to space them, one per scanout. That holds only while the
// runtime actually throttles the wait. Measured against MSFS 2024: VDXR
// blocks it for a metronomic 9.95-9.97 ms and the pair goes out 11.11 ms
// apart, exactly as intended; SteamVR with the Pimax driver returns it in
// 1.55 ms, so the presenter free-runs and submits the pair 1.12 ms apart -
// both inside one 11.11 ms window - followed by a 21.1 ms gap.
//
// A compositor holding one submitted frame at a time then never scans out the
// first of each pair: the second replaces it. Half the generated frames are
// discarded before they are ever displayed, which is why the layer's own
// overlay reported a steady 90 while the compositor reported 10% reprojection
// and about 80 FPS, and why neither pipeline depth nor synthesis readiness
// moved the result - the frames were being dropped for their timing, never
// for their contents.
//
// Pacing here rather than trusting the wait costs nothing where the wait
// already paces: the elapsed check passes immediately and the runtime's own
// blocking still sets the cadence. The wait is interruptible, and it happens
// inside the begun frame, so the runtime measures a frame that contains the
// work actually being done rather than an empty window. It must not run
// under presenter_content_mutex - waiting for presenter progress while
// holding that lock has deadlocked this layer twice.
// Whether the schedule's phase is being set from the compositor's own frame
// clock. When it is, this is the only thing allowed to move the schedule: the
// drift servo, the slot corrector and the vsync phase lock all stand down,
// because two controllers on one variable is the failure this layer keeps
// rediscovering.
[[nodiscard]] bool measured_pace_active(
    const std::shared_ptr<SessionState>& state) noexcept {
    return state->steamvr_delivery && state->dispatch &&
        state->dispatch->steamvr_runtime;
}

// Holds presenter_next_submit at a fixed offset from a real vsync, for runtimes
// where nothing else knows where the scanout is.
//
// Returns the correction applied, in nanoseconds, and writes the error it saw
// before correcting. Zero means it did nothing: no connection, no anchor - the
// runtime is explicitly allowed to have no vsync times - the grid was already
// where it should be, or the measured pace owns the schedule.
//
// Off the frame path: a quarter second apart, on the presenter thread, and
// never while the presenter mutex is held.
//
// Caller holds presenter_mutex.
[[nodiscard]] std::int64_t apply_vsync_phase_lock(
    const std::shared_ptr<SessionState>& state,
    std::chrono::nanoseconds period,
    std::int64_t* error_out,
    std::int64_t* cost_out) noexcept {
    if (error_out != nullptr) {
        *error_out = 0;
    }
    if (cost_out != nullptr) {
        *cost_out = 0;
    }
    if (period <= std::chrono::nanoseconds::zero()) {
        return 0;
    }
    const auto anchor = state->steamvr_delivery->vsync_anchor();
    if (!anchor) {
        return 0;
    }
    if (cost_out != nullptr) {
        *cost_out = anchor->cost.count();
    }
    // Where the schedule sits within one scanout interval, measured from the
    // anchor. Modulo, so it does not matter how many periods separate them.
    const auto since = state->presenter_next_submit - anchor->at;
    auto phase = since % period;
    if (phase < std::chrono::nanoseconds::zero()) {
        phase += period;
    }
    if (!state->presenter_vsync_offset_valid) {
        // The schedule is normally given its phase where it is seeded, before
        // anything has had a chance to move it. This covers the case where no
        // vsync anchor was available then: take the first phase seen rather
        // than averaging a window, because the window is time the grid spends
        // with nothing holding it.
        state->presenter_vsync_offset = phase;
        state->presenter_vsync_offset_valid = true;
        return 0;
    }
    // Correcting needs a grid that is already keeping rate - one skipping slots
    // has no stable phase to hold - but the sampling above does not, which is
    // why the gate is here and not at the call site.
    if (state->presenter_on_grid_streak < kPhaseCorrectionGridStreak) {
        return 0;
    }
    // Signed distance to the held offset, taken the short way round so a grid
    // just past the offset is pulled back rather than dragged a whole period
    // forward. Getting this wrong is what section 13 of the low-headroom notes
    // cost, in the phase reference that had the same shape.
    auto error = phase - state->presenter_vsync_offset;
    if (error > period / 2) {
        error -= period;
    } else if (error < -(period / 2)) {
        error += period;
    }
    if (error_out != nullptr) {
        *error_out = error.count();
    }
    // Observe, but do not act, where the measured pace owns the schedule.
    //
    // This lock predates both the measured pace and the acquisition step, and
    // it holds the schedule at `presenter_vsync_offset` - the phase the grid
    // happened to rest at when it was seeded. That was the whole design when it
    // was the only phase mechanism. It stopped being one the moment a
    // controller arrived whose job is to move the grid *off* its seed, towards
    // the compositor's own deadline: the two then pull to targets that have no
    // reason to agree, and the seed is not chosen, so the disagreement is
    // whatever the session happened to start at.
    //
    // Measured on Hogwarts through UEVR: 774 evaluations across 45 seconds of
    // generation, *every one* of them pinned at this function's clamp with a
    // standing error of +3.5 ms that never closed, against an offset fixed at
    // 4.215 ms while the acquisition was pulling towards roughly 8.4. The
    // acquisition corrected on 97-100% of real frames and never went quiet,
    // GetFrameTimeRemaining sat at 3.3 ms against its 2.5 ms target for the
    // whole run, and delivery held 78-87 where single seconds reached 90.
    //
    // So the offset keeps being sampled and recorded - it is the reference the
    // `905` record is read against, and a capture should still show what this
    // would have done - but the schedule is left to the one controller aimed at
    // a target the compositor actually stated.
    if (measured_pace_active(state)) {
        return 0;
    }
    // A fraction of the error, bounded. Drift is a slow accumulation, so the
    // correction that cancels it can be slow too, and a small step cannot move
    // the grid far enough in one go to matter if the anchor was wrong.
    auto correction = error / 8;
    const auto limit = period / 32;
    if (correction > limit) {
        correction = limit;
    } else if (correction < -limit) {
        correction = -limit;
    }
    if (correction == std::chrono::nanoseconds::zero()) {
        return 0;
    }
    state->presenter_next_submit -= correction;
    return correction.count();
}

// How long before its hand-over a frame's first synthetic has to be written
// for the 3X release delay to count it on time, on SteamVR. See
// triple_release.
constexpr auto kTripleReadinessMargin = std::chrono::nanoseconds(4'000'000);

struct TripleReleaseReport {
    std::int64_t delay_us{-1};
    std::int64_t ceiling_us{};
    std::uint32_t late{};
    std::uint32_t unwritten{};
    // The slack test's window (off SteamVR); see 802 below.
    bool slack_valid{};
    std::int64_t slack_low_us{};
    std::int64_t slack_median_us{};
};

void fill_triple_release_report(
    const xrfg::latency::TripleReleaseWindow& window,
    TripleReleaseReport* report) noexcept {
    if (!window.closed || report == nullptr) {
        return;
    }
    report->delay_us = window.delay / 1000;
    report->ceiling_us = window.ceiling / 1000;
    report->late = window.late;
    report->unwritten = window.unwritten;
    report->slack_valid = window.slack_valid;
    report->slack_low_us = window.slack_low / 1000;
    report->slack_median_us = window.slack_median / 1000;
}

// DCS VR Control (0004): the slack samples reported since the last cycle,
// judged by the release delay off SteamVR (see LeadReadiness and
// xrfg::latency::observe_triple_slack). A sample made under an earlier
// tuner epoch - before a switch reset the tuner - is dropped.
// presenter_mutex held; the sink's own mutex is taken inside it and never
// the other way round.
void drain_triple_slack(
    SessionState& state, TripleReleaseReport* report) noexcept {
    std::vector<TripleSlackSink::Sample> samples;
    try {
        std::scoped_lock lock(state.triple_slack_sink.mutex);
        samples.swap(state.triple_slack_sink.samples);
    } catch (...) {
        return;
    }
    const std::uint32_t epoch = state.triple_release_epoch.load();
    for (const auto& [sample_epoch, slack, handed_late] : samples) {
        if (sample_epoch != epoch) {
            continue;
        }
        // DCS VR Control (0009): off SteamVR the deeper pipeline judges
        // each first synthetic here, by when it was written against its
        // hand-over (see xrfg::latency::triple_depth_leader_late).
        // DCS Control (0029): and whether it had room to spare, which over
        // enough windows gives a slot back.
        if (state.triple_depth.active && !state.dispatch->steamvr_runtime &&
            state.frames_per_application_frame > 2) {
            const auto leader_period = static_cast<xrfg::latency::Nanoseconds>(
                state.presenter_display_period);
            static_cast<void>(state.triple_depth.observe_leader(
                xrfg::latency::triple_depth_leader_late(
                    slack, leader_period, handed_late),
                xrfg::latency::triple_depth_leader_spare(
                    slack, leader_period, handed_late)));
        }
        // DCS VR Control (0007): with the deeper pipeline a period of it is
        // the depth, kept in hand. DCS VR Control (0008): once a slot has
        // been taken; until then there is no such period.
        const auto period = static_cast<xrfg::latency::Nanoseconds>(
            state.presenter_display_period);
        fill_triple_release_report(
            xrfg::latency::observe_triple_slack(
                state.triple_release,
                period,
                xrfg::latency::triple_slack_for_tuner(
                    slack, period, state.triple_depth.slots > 0)),
            report);
    }
}

// A slot due a first synthetic came with nothing queued: as late as a slot
// can be.
void report_triple_slot_missed(SessionState& state) noexcept {
    try {
        std::scoped_lock lock(state.triple_slack_sink.mutex);
        if (state.triple_slack_sink.samples.size() < 256) {
            state.triple_slack_sink.samples.push_back(TripleSlackSink::Sample{
                state.triple_release_epoch.load(),
                -static_cast<std::int64_t>(state.presenter_display_period),
                true});
        }
    } catch (...) {
    }
}

// Whether the next submission is a frame's first synthetic, queued and
// written. presenter_mutex held.
[[nodiscard]] bool triple_leader_ready(const SessionState& state) noexcept {
    if (state.presenter_submissions.empty()) {
        return false;
    }
    const auto& front = state.presenter_submissions.front();
    return front->owned_frame && front->owned_frame->leads_frame &&
        synthetic_output_ready(*front->owned_frame);
}

// DCS VR Control (0006): whether the late-frame skip may re-present this
// frame in a later slot: a real frame (not a synthetic) whose every layer is
// one of the layer's own projection layers - views on private swapchains,
// chains stripped (make_presenter_owned_frame) - so nothing in it is an
// application swapchain the application could be writing by then, or a layer
// kind whose handles the presenter does not own. The space it names is the
// application's, as on every repeat; destroying one settles the presenter and
// drops this frame first (PresenterResourceLifetimeGuard).
[[nodiscard]] bool skip_repeat_safe(const GeneratedFrameEndInfo& frame) noexcept {
    return !frame.synthetic && frame.composition_layers.empty() &&
        !frame.projections.empty() &&
        frame.info.layerCount == frame.projections.size();
}

// DCS VR Control (0006): this slot - the one after a real frame, in 3X off
// SteamVR - is re-presented by the late-frame skip: there is a frame to
// re-present, and either the frame waiting is one made under the skip or
// nothing is waiting and the skip is on. A first synthetic made before the
// skip engaged keeps its slot. presenter_mutex held.
[[nodiscard]] bool late_skip_slot_due_locked(const SessionState& state) noexcept {
    if (!state.presenter_previous_real || !state.presenter_skip_repeat ||
        state.frames_per_application_frame <= 2 ||
        state.dispatch->steamvr_runtime) {
        return false;
    }
    if (state.presenter_submissions.empty()) {
        return state.late_skip_active.load();
    }
    const auto& front = state.presenter_submissions.front();
    return front->owned_frame && front->owned_frame->synthetic &&
        front->owned_frame->skip_led;
}

// DCS VR Control (0007): this slot - the one after a real frame, in 3X with
// the deeper pipeline - is re-presented to put every later frame a slot
// deeper (xrfg::latency::TripleDepth): a slot is wanted, the frame waiting is
// a first synthetic - or the late-frame skip's one synthetic, whose slot the
// skip would re-present all the same - or nothing is, and there is a frame to
// re-present. presenter_mutex held.
[[nodiscard]] const std::shared_ptr<GeneratedFrameEndInfo>&
triple_depth_repeat_locked(const SessionState& state) noexcept {
    return state.presenter_last_frame ? state.presenter_last_frame
                                      : state.presenter_skip_repeat;
}

// DCS Control (0050): the frame the 2X deeper pipeline's hold re-presents
// (xrfg::latency::deep_hold_repeat): the presenter's last frame, or, under
// `[ofxr] pipelined_deep_hold`, at 2X with the deeper pipeline on a
// pipelined presenter (which keeps no last frame: see the release of
// presenter_last_frame after a submission), the late-frame skip's copy of
// the last real frame - made of the layer's own projection layers only - as
// long as no later frame's capture has begun writing the private slot it
// names. Null: nothing to re-present. presenter_mutex held.
[[nodiscard]] std::shared_ptr<GeneratedFrameEndInfo> hold_repeat_locked(
    const SessionState& state) noexcept {
    xrfg::latency::RepeatCandidate candidate{};
    if (const auto& repeat = state.presenter_skip_repeat) {
        candidate.present = true;
        candidate.synthetic = repeat->synthetic;
        candidate.composition_layers = repeat->composition_layers.size();
        candidate.projections = repeat->projections.size();
        candidate.layer_count = repeat->info.layerCount;
        candidate.capture_epoch = repeat->capture_epoch;
    }
    switch (xrfg::latency::deep_hold_repeat(
        state.presenter_last_frame != nullptr,
        candidate,
        state.pipelined_deep_hold,
        state.deep_pipeline,
        state.frames_per_application_frame.load(),
        state.pipelined_presenter_mode,
        state.capture_epoch,
        kCurrentSlotCount)) {
    case xrfg::latency::DeepHoldRepeat::last_frame:
        return state.presenter_last_frame;
    case xrfg::latency::DeepHoldRepeat::skip_repeat:
        return state.presenter_skip_repeat;
    default:
        return nullptr;
    }
}

// DCS Control (0059): at adaptive cadence's 1X, a slot whose application
// frame has not come is not waited for past its deadline
// (xrfg::latency::cadence_one_deadline) when the 2X hold has a real frame to
// re-present instead (hold_repeat_locked: `[ofxr] pipelined_deep_hold`, a
// pipelined presenter with the late-frame skip's copy): the slot re-presents
// it (407) and the frame takes the next one. Before, the presenter waited for
// the frame however late it was: an application a few ms behind its slot
// (DCS at its own 90 fps limiter after one long frame) stayed behind it for
// good, every hand-over late, until the runtime dropped a slot. Nothing
// queued, nothing the presenter keeps. presenter_mutex held.
// DCS Control (0060): split - the slot's own conditions here, and the
// application's activity (cadence_application_idle_now) beside them.
[[nodiscard]] bool cadence_one_deadline_due_locked(const SessionState& state) noexcept {
    return state.cadence_running.load(std::memory_order_relaxed) &&
        state.cadence_hold.load(std::memory_order_relaxed) == 1 &&
        state.presenter_last_frame == nullptr &&
        state.presenter_submissions.empty() &&
        state.presenter_display_period > 0 &&
        !state.presenter_stop_requested &&
        XR_SUCCEEDED(state.presenter_failure) &&
        hold_repeat_locked(state) != nullptr;
}

// DCS Control (0060): the application has stopped submitting (see
// xrfg::latency::cadence_application_idle), or the runtime is stopping its
// session: the 1X deadline stands down and the presenter waits as it did
// before 0059, for a frame or the teardown. presenter_mutex held.
// DCS Control (0061): idle past max(two periods, 150 ms); the session
// stopping still at once (both in cadence_application_idle).
[[nodiscard]] bool cadence_application_idle_now(const SessionState& state) noexcept {
    return xrfg::latency::cadence_application_idle(
        state.application_end_frames_inside.load(std::memory_order_acquire) != 0,
        state.application_end_activity_ns.load(std::memory_order_acquire),
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count(),
        static_cast<xrfg::latency::Nanoseconds>(state.presenter_display_period),
        state.application_session_ending.load(std::memory_order_relaxed));
}

[[nodiscard]] bool cadence_one_deadline_armed_locked(const SessionState& state) noexcept {
    return cadence_one_deadline_due_locked(state) &&
        !cadence_application_idle_now(state); // DCS Control (0060)
}

[[nodiscard]] bool triple_depth_slot_due_locked(const SessionState& state) noexcept {
    if (!state.triple_depth.pending || !state.deep_pipeline ||
        state.frames_per_application_frame <= 2 ||
        !state.presenter_previous_real ||
        triple_depth_repeat_locked(state) == nullptr) {
        return false;
    }
    if (state.presenter_submissions.empty()) {
        return true;
    }
    const auto& front = state.presenter_submissions.front();
    return front->owned_frame && front->owned_frame->synthetic &&
        front->owned_frame->leads_frame;
}

// DCS Control (0029): a slot of the deeper pipeline can be given back at
// this slot (xrfg::latency::TripleDepth::give_back): a first synthetic, not
// one made under the late-frame skip, waits in front with its output
// written, and its frame's second synthetic, written too, right behind it.
// presenter_mutex held.
[[nodiscard]] bool triple_depth_drop_safe_locked(const SessionState& state) noexcept {
    if (!state.deep_pipeline || state.frames_per_application_frame <= 2 ||
        state.presenter_submissions.size() < 2) {
        return false;
    }
    const auto& front = state.presenter_submissions[0];
    const auto& next = state.presenter_submissions[1];
    return front->owned_frame && front->owned_frame->synthetic &&
        front->owned_frame->leads_frame && !front->owned_frame->skip_led &&
        synthetic_output_ready(*front->owned_frame) &&
        next->owned_frame && next->owned_frame->synthetic &&
        !next->owned_frame->leads_frame &&
        synthetic_output_ready(*next->owned_frame);
}

// DCS VR Control (0006): once a second on the presenter thread, the
// submission_timing records (see bridge_flight_logger.hpp): result=1 the
// submissions and the late ones by kind, result=2 in 3X off SteamVR the
// late-frame skip. Not under presenter_mutex.
void log_submission_timing(
    SessionState& state,
    std::chrono::steady_clock::time_point now,
    bool skip_controlled) noexcept {
    if (now < state.submission_tally_at) {
        return;
    }
    const bool first = state.submission_tally_at ==
        std::chrono::steady_clock::time_point{};
    state.submission_tally_at = now + std::chrono::seconds(1);
    if (!first) {
        const auto& tally = state.submission_tally;
        const auto pack = [](const std::array<std::uint32_t, 4>& counts) {
            std::uint64_t packed = 0;
            for (std::size_t index = 0; index < counts.size(); ++index) {
                packed |= std::min<std::uint64_t>(counts[index], 0xFFFFU)
                    << (16 * index);
            }
            return packed;
        };
        const auto us = [](xrfg::latency::Nanoseconds value) {
            return std::min<std::uint64_t>(
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, value / 1000)),
                0xFFFFFFFFULL);
        };
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::submission_timing,
            1,
            pack(tally.frames),
            pack(tally.late),
            us(tally.worst_gen1) | (us(tally.worst) << 32));
        if (skip_controlled && state.frames_per_application_frame > 2) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::submission_timing,
                2,
                state.late_skip_active.load() ? 1U : 0U,
                std::min<std::uint64_t>(state.skip_slots_second, 0xFFFFU) |
                    (std::min<std::uint64_t>(state.skip_unavailable_second, 0xFFFFU)
                     << 16),
                state.skip_ready_second);
        }
    }
    state.submission_tally.reset();
    state.skip_slots_second = 0;
    state.skip_unavailable_second = 0;
    state.skip_ready_second = 0;
}

// One observation for the 3X release delay, and the step when a window of
// them closes; see xrfg::latency::TripleReleaseTuner. The yes/no readiness
// test, which only SteamVR still uses; off SteamVR the tuner is fed the
// slack samples instead (drain_triple_slack, since 0004). presenter_mutex held;
// the report is for the caller to record once it has let go.
void observe_triple_release(
    SessionState& state,
    bool leader_ready,
    TripleReleaseReport* report) noexcept {
    fill_triple_release_report(
        xrfg::latency::observe_triple_release(
            state.triple_release,
            static_cast<xrfg::latency::Nanoseconds>(
                state.presenter_display_period),
            !leader_ready),
        report);
}

// 801: the 3X release delay, once a window. a the delay in microseconds; b
// how many of the window's thirty first synthetics were late by the test in
// force, with the count handed over unwritten in the bits above 16; c the
// ceiling in microseconds. Off SteamVR the test in force is the hand-over
// itself, so there the two counts agree except for slots that found nothing
// queued.
//
// DCS VR Control (0004): off SteamVR the window is the slack test's, and
// "late" counts first synthetics written after their hand-over (or slots
// that came with nothing queued). It is followed by 802: a the window's
// second-lowest slack (the one judged) and b its median, both in
// microseconds biased by 1,000,000 (below 1,000,000 is written after the
// hand-over), c the delay now in force in microseconds.
void log_triple_release(const TripleReleaseReport& report) noexcept {
    if (report.delay_us < 0) {
        return;
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition,
        801,
        static_cast<std::uint64_t>(report.delay_us),
        report.late | (static_cast<std::uint64_t>(report.unwritten) << 16),
        static_cast<std::uint64_t>(report.ceiling_us));
    if (report.slack_valid) {
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            802,
            static_cast<std::uint64_t>(std::max<std::int64_t>(
                0, report.slack_low_us + 1'000'000)),
            static_cast<std::uint64_t>(std::max<std::int64_t>(
                0, report.slack_median_us + 1'000'000)),
            static_cast<std::uint64_t>(report.delay_us));
    }
}

void pace_presenter_submission(
    const std::shared_ptr<SessionState>& state) noexcept {
    try {
        const auto entered = std::chrono::steady_clock::now();
        std::int64_t behind_us = 0;
        std::chrono::nanoseconds remaining{0};
        // -1 pulled earlier off the ceiling, +1 pushed later off the floor.
        int pace_band_correction = 0;
        // A runtime other than SteamVR paces the presenter with its own
        // xrWaitFrame and the grid is not held; what remains is the floor
        // between hand-overs. See presenter_last_end_returned_at. Recorded as
        // result=5, after the lock: a the hold in microseconds, b 1 where the
        // floor held, so a capture tells a paced cycle from a spaced one.
        if (!state->dispatch->steamvr_runtime) {
            std::chrono::nanoseconds floor_remaining{0};
            {
                std::scoped_lock lock(state->presenter_mutex);
                if (state->presenter_display_period > 0 &&
                    state->presenter_last_end_returned_at !=
                        std::chrono::steady_clock::time_point{}) {
                    const auto period = std::chrono::nanoseconds(
                        static_cast<std::int64_t>(
                            state->presenter_display_period));
                    floor_remaining = std::chrono::duration_cast<
                        std::chrono::nanoseconds>(
                        state->presenter_last_end_returned_at + period / 2 -
                        entered);
                }
            }
            if (floor_remaining > std::chrono::nanoseconds::zero()) {
                if (state->presenter_pace_timer == nullptr) {
                    state->presenter_pace_timer = CreateWaitableTimerExW(
                        nullptr,
                        nullptr,
                        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                        TIMER_ALL_ACCESS);
                    if (state->presenter_pace_timer == nullptr) {
                        state->presenter_pace_timer = CreateWaitableTimerExW(
                            nullptr, nullptr, 0, TIMER_ALL_ACCESS);
                    }
                }
                if (state->presenter_pace_timer != nullptr) {
                    LARGE_INTEGER due{};
                    due.QuadPart = -(floor_remaining.count() / 100);
                    if (SetWaitableTimer(
                            state->presenter_pace_timer,
                            &due, 0, nullptr, nullptr, FALSE)) {
                        static_cast<void>(WaitForSingleObject(
                            state->presenter_pace_timer, INFINITE));
                    }
                }
            }
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_pace,
                5,
                static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - entered)
                        .count()),
                floor_remaining > std::chrono::nanoseconds::zero() ? 1u : 0u,
                0);
            return;
        }
        {
            std::scoped_lock lock(state->presenter_mutex);
            if (!state->presenter_schedule_valid ||
                state->presenter_display_period <= 0 ||
                state->presenter_stop_requested) {
                return;
            }
            const auto period = std::chrono::nanoseconds(
                static_cast<std::int64_t>(state->presenter_display_period));
            auto ready_at = state->presenter_next_submit;
            behind_us =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    entered - ready_at)
                    .count();
            if (ready_at > entered) {
                // Never hold longer than one period, whatever the schedule
                // says. Pacing exists to stop submissions bunching up; it must
                // never be able to hold the presenter back instead.
                ready_at = std::min(ready_at, entered + period);
                remaining = ready_at - entered;
            }
            {
                // The one restoring force on the grid's phase. Every other
                // path here moves the deadline later - the catch-up adds whole
                // periods, the step-over adds one - and the phase reference
                // below cannot pull it back, because it tracks whatever phase
                // the presenter is already holding and so has no opinion about
                // a grid that is self-consistent and parked at the worst place
                // in the period. Left alone the schedule ratchets to the end
                // of the period and stays there.
                //
                // Measured in Callisto Protocol on SteamVR: V155 held 10.30 ms
                // of an 11.11 ms period, dead flat from the seventh second to
                // the end of the run, with 45.0 in, 90.0 out, an 11.111 ms
                // grid and no skips or bunching at all. Every submission
                // landed as late in its period as it could, the compositor
                // kept the real frame and dropped the synthetic, and the
                // headset showed 45. The builds that worked held 1.7 to 9.6 ms
                // and moved about.
                //
                // `entered` is the moment the runtime's own xrWaitFrame
                // released this presenter, so the hold is measured against the
                // runtime's timeline rather than the layer's own, and the
                // threshold means something absolute. Three quarters leaves
                // the working range untouched and only acts on a schedule that
                // has walked to the end.
                //
                // There is a floor as well as a ceiling, and it is not
                // symmetry for its own sake. This hold *is* the window the
                // runtime measures its client across: the pace runs inside the
                // begun frame precisely so that begin-to-end spans the real
                // work rather than an empty gap (47d8590). Let the hold reach
                // zero and begin and end go back to back again, the runtime is
                // handed a frame that costs a millisecond, and it schedules
                // against that - asking for the frame late, assuming it will
                // be ready, and reprojecting when it is not.
                //
                // That regressed here. The phase correction walks the grid
                // earlier and nothing bounded it from below, so in The
                // Witcher 3 the measured window fell from 8.0 ms at 35 s to
                // 0.06 ms at 50 s, with 97.3% of frames reporting under a
                // millisecond, and recovered only when the catch-up and
                // step-over had pushed the schedule back later. Twenty-five
                // seconds of the runtime scheduling against an empty client,
                // with the layer's own view a flawless 45 in, 90 out, 11.111
                // ms grid, no skips and no bunching throughout.
                //
                // So drive the hold into a band rather than off one edge. A
                // quarter to three quarters of a period brackets the 5.7 to
                // 8.5 ms the healthy stretches of that same run held, and
                // since every other path moves the deadline later the
                // schedule settles near the top of the band, which is also
                // where the measured window is longest.
                //
                // The floor applies when the presenter is already past its
                // deadline too - `remaining` is zero there, and that is the
                // case that empties the window completely.
                //
                // Both ends wait for a run of on-grid submissions, for the
                // same reason the phase reference does: a grid that is
                // skipping slots has no stable phase to correct towards, and
                // correcting one anyway closes a loop. Measured in Atomic
                // Heart on V157, where the application hitched to 16-33/s for
                // four seconds: the starvation skips pushed the grid later
                // through the catch-up, that lifted the hold over the ceiling,
                // the pull then fired on 44-83% of frames and held the grid at
                // 10.55-10.78 ms against 11.111, and running fast tripped the
                // step-over into the next skip. It sustained itself for nine
                // seconds after the application was back at 43-45/s, throwing
                // away five to seven slots a second where two would have done,
                // and stopped only when the hold drifted back under the
                // ceiling on its own.
                //
                // The gate costs nothing in the cases the band exists for.
                // Both were clean grids: Callisto parked at the ceiling for
                // 47 s with no skips at all, and The Witcher 3 walked to the
                // floor with 0.0-0.4 skips a second.
                const auto band_ceiling = period * 3 / 4;
                if (state->presenter_vsync_offset_valid) {
                    // The measured pace owns the schedule wherever there is a
                    // compositor to ask. A valid offset means exactly that: it
                    // is only ever set where an OpenVR anchor was available.
                    //
                    // This band predates every measured mechanism here and
                    // approximates their job by inference - it has no reference
                    // for where the scanout is, so it watches the hold and
                    // shoves the grid a sixteenth of a period when the hold
                    // leaves a band. Run alongside one, the two write one
                    // variable and this one wins: a capture recorded 1334 of
                    // these corrections, 0.694 ms each, about 926 ms of
                    // commanded displacement, against some 196 ms from the
                    // controller it was competing with over the same session.
                    // Roughly five to one.
                    //
                    // Measured, the grid oscillated between 7.1 and 8.6 ms of
                    // the scanout interval on a two to three second rhythm, and
                    // delivery followed it exactly: 54-100% of submitted frames
                    // scanned out at the low phase, 0-12% at the high one. No
                    // phase could be made to hold, because this kept moving it.
                    //
                    // So it yields where the schedule is placed from a reading,
                    // and keeps its old behaviour where it is not - no anchor,
                    // or a runtime that reports no vsync times.
                } else if (state->presenter_on_grid_streak <
                    kPhaseCorrectionGridStreak) {
                    // Rate is wrong; leave the schedule alone.
                } else if (remaining > band_ceiling) {
                    state->presenter_next_submit -= period / 16;
                    pace_band_correction = -1;
                } else if (remaining < period / 4) {
                    state->presenter_next_submit += period / 16;
                    pace_band_correction = 1;
                }
            }
        }
        // Pace against the compositor's own frame clock where it can be asked,
        // rather than against a steady_clock grid.
        //
        // GetFrameTimeRemaining reports how long is left in the frame the
        // compositor is currently assembling, and it falls one for one with
        // wall time - so waiting `remaining - target` puts the submission at a
        // chosen point in that frame exactly, with no phase to choose, inherit
        // or hold, and nothing running on this machine's clock to drift against.
        //
        // The target is a constant and not a per-machine one, because it is
        // expressed in the compositor's clock. Measured on 3961 paired samples:
        // submitting with under 3 ms left put the frame two scanouts ahead of
        // its view, and 2422 of those 2425 frames were scanned out. Submitting
        // with more left put it one scanout ahead, and only half survived - the
        // frame is taken for the frame already being assembled instead of the
        // next one, so it has a single interval of lead instead of two.
        //
        // 1.5 ms sits in the middle of that band with room on both sides for
        // the pair's own spread and for the 0.14 ms the reading moves frame to
        // frame.
        //
        // Nothing to converge on: the reading is exact, so this is arithmetic
        // rather than a controller. If the moment has already passed, submit
        // now and let the next frame land properly.
        //
        // SteamVR only. Every other runtime keeps the grid untouched.
        if (measured_pace_active(state)) {
            // How much of the compositor's frame to leave in hand when the
            // submission lands.
            //
            // Margin against the application's jitter, not against the
            // deadline. The application holds half rate exactly - 22.20 ms in
            // every window measured - but the *spread* of its arrivals tracks
            // the losses: 0.76 to 0.85 ms while 96-100% of frames were scanned
            // out, 1.30 to 2.10 ms in the stretches that dipped to 87-94%. Its
            // GPU cost does not track them at all, 10.77 ms in a dip against
            // 10.75 in the best window.
            //
            // A late arrival delays the submission, which spends margin. At
            // 1.5 ms of target - and about 1.07 ms actually reached, the rest
            // going to work between the sleep and the submission - a 2 ms
            // wobble puts the frame past the compositor's deadline, where it is
            // shown on a vsync other than the one it was predicted for. Which
            // is the whole of what a dip looks like in the records.
            //
            // Fixed for the session, and the value and the reasoning are on
            // presenter_submit_margin itself.
            const auto submit_target_remaining =
                state->presenter_submit_margin;
            if (const auto left =
                    state->steamvr_delivery->frame_time_remaining()) {
                // Read here, but do not move the schedule from here. The
                // acquisition step beside the `905` record owns the phase.
                //
                // This reading is taken *before* the hold and the submission
                // happens a hold later - about 9.9 ms of an 11.11 ms scanout -
                // while `submit_target_remaining` describes where the
                // compositor should be *at the submission*. The two are very
                // nearly a whole scanout apart, so the mismatch does not show
                // up as an obvious ten milliseconds: it wraps, and comes back
                // as a plausible half-millisecond error of the wrong sign.
                //
                // Measured on Hogwarts through UEVR, per submission:
                //
                //   left at this reading   13.08 ms   (past the 11.11 scanout)
                //   left at the submission  2.89 ms
                //   hold                    9.88 ms
                //
                // 13.08 - 2.5 wraps to -0.53 ms, so the step ran against its
                // negative clamp on 68.6% of 6753 submissions, mean -42.2 us,
                // pulling the grid earlier by about 4 ms a second without pause.
                // The acquisition spent its entire budget cancelling exactly
                // that: in the healthy window the two summed to -20.0 and +20.0
                // ms per five seconds and netted 0.00. Delivery then rested
                // wherever the two balanced rather than at the target, held
                // 89-90 while the balance held, and fell to 74 as the
                // application's arrival spread widened and moved it.
                //
                // So the reading and the record stay - the record is how a
                // capture shows what this would have commanded - and the
                // schedule is left to the one controller that reads the
                // compositor at the moment the frame actually goes out.
                //
                // The step is recorded under result=4 rather than 3: same
                // fields, and the different code says it was computed and not
                // applied.
                const auto scanout = std::chrono::nanoseconds(
                    static_cast<std::int64_t>(state->presenter_display_period));
                auto error = *left - submit_target_remaining;
                if (scanout > std::chrono::nanoseconds::zero()) {
                    while (error > scanout / 2) {
                        error -= scanout;
                    }
                    while (error < -(scanout / 2)) {
                        error += scanout;
                    }
                }
                constexpr auto kMeasuredStepCeiling =
                    std::chrono::nanoseconds(50'000);
                const auto step = std::clamp(
                    error / 8, -kMeasuredStepCeiling, kMeasuredStepCeiling);
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_pace,
                    4,
                    static_cast<std::uint64_t>(left->count()),
                    static_cast<std::uint64_t>(step.count() + 1'000'000),
                    static_cast<std::uint64_t>(remaining.count()));
            }
        }
        // Slept without the lock: the application thread enqueues against this
        // mutex, and a paced presenter holding it would stall the very frame
        // it is waiting for.
        const auto hold = [&](std::chrono::nanoseconds duration) {
            if (duration <= std::chrono::nanoseconds::zero()) {
                return;
            }
            if (state->presenter_pace_timer == nullptr) {
                state->presenter_pace_timer = CreateWaitableTimerExW(
                    nullptr,
                    nullptr,
                    CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                    TIMER_ALL_ACCESS);
                if (state->presenter_pace_timer == nullptr) {
                    // Pre-1803, or the flag was refused. A coarse timer still
                    // beats the condition variable's tick rounding.
                    state->presenter_pace_timer = CreateWaitableTimerExW(
                        nullptr, nullptr, 0, TIMER_ALL_ACCESS);
                }
            }
            if (state->presenter_pace_timer != nullptr) {
                LARGE_INTEGER due{};
                // Negative is relative, in 100 ns units.
                due.QuadPart = -(duration.count() / 100);
                if (SetWaitableTimer(
                        state->presenter_pace_timer,
                        &due,
                        0,
                        nullptr,
                        nullptr,
                        FALSE)) {
                    static_cast<void>(WaitForSingleObject(
                        state->presenter_pace_timer, INFINITE));
                }
            }
        };
        // 3X: the look at the next frame's first synthetic, the margin
        // before its hand-over. The hold is split in two for it and ends
        // where it always did, on a deadline taken before either part.
        bool probe_due = false;
        if (state->frames_per_application_frame > 2) {
            std::scoped_lock lock(state->presenter_mutex);
            probe_due = state->triple_release_probe_due;
            state->triple_release_probe_due = false;
        }
        if (probe_due) {
            const auto deadline = entered + remaining;
            hold(remaining - kTripleReadinessMargin);
            TripleReleaseReport report{};
            {
                std::scoped_lock lock(state->presenter_mutex);
                observe_triple_release(
                    *state, triple_leader_ready(*state), &report);
            }
            log_triple_release(report);
            hold(std::chrono::duration_cast<std::chrono::nanoseconds>(
                deadline - std::chrono::steady_clock::now()));
        } else {
            hold(remaining);
        }
        // result=1 marks a frame where the hold had reached the ceiling and
        // the grid was pulled back off it, result=2 one pushed up off the
        // floor, so a capture shows which edge the schedule is being held away
        // from and whether the band is working or fighting.
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_pace,
            pace_band_correction < 0 ? 1 : (pace_band_correction > 0 ? 2 : 0),
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - entered)
                    .count()),
            static_cast<std::uint64_t>(behind_us < 0 ? -behind_us : behind_us),
            behind_us > 0 ? 1u : 0u);
    } catch (...) {
    }
}

void continuous_presenter_main(
    const std::shared_ptr<SessionState>& state) noexcept {
    // DCS Control (0042): the thread's OS id, for tooling that looks for it.
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition, 960,
        GetCurrentThreadId(), 0, 0);
    for (;;) {
        // DCS Control (0061): a teardown that came while this thread was past
        // its slot's wait, at 1X: 408 c=2 (as after the wait below), recorded
        // after the lock.
        bool stop_one_stood_down = false;
        std::int64_t stop_activity_ns = 0;
        {
            std::scoped_lock lock(state->presenter_mutex);
            if (state->presenter_stop_requested) {
                if (!state->cadence_one_idle_logged &&
                    state->cadence_running.load(std::memory_order_relaxed) &&
                    state->cadence_hold.load(std::memory_order_relaxed) == 1 &&
                    hold_repeat_locked(*state) != nullptr) {
                    state->cadence_one_idle_logged = true;
                    stop_one_stood_down = true;
                    stop_activity_ns =
                        state->application_end_activity_ns.load(std::memory_order_acquire);
                }
                if (!stop_one_stood_down) {
                    break;
                }
            }
        }
        if (stop_one_stood_down) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                408,
                stop_activity_ns != 0
                    ? static_cast<std::uint64_t>(std::max<std::int64_t>(0,
                          std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                                  .count() - stop_activity_ns) / 1000)
                    : 0U,
                static_cast<std::uint64_t>(state->presenter_display_period / 1000),
                2);
            break;
        }


        XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frame_state{XR_TYPE_FRAME_STATE};
        XrResult wait_result = XR_SUCCESS;
        std::optional<XrFrameState> adopted_frame_state;
        {
            std::scoped_lock lock(state->presenter_mutex);
            if (state->presenter_adopted_frame_state_valid) {
                adopted_frame_state = state->presenter_adopted_frame_state;
                state->presenter_adopted_frame_state_valid = false;
            }
        }
        if (adopted_frame_state) {
            // The application's wait the runtime still holds un-begun; see
            // presenter_adopted_frame_state. Asking the runtime for another
            // frame here blocked until this one was begun, which nothing
            // was going to do.
            frame_state = *adopted_frame_state;
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                500,
                static_cast<std::uint64_t>(frame_state.predictedDisplayTime),
                static_cast<std::uint64_t>(frame_state.predictedDisplayPeriod),
                frame_state.shouldRender);
        } else {
            const auto wait_token = xrfg::bridge_flight_logger().begin(
                xrfg::BridgeFlightOperation::internal_wait_frame,
                handle_value(state->handle));
            wait_result = with_runtime_entry_for_wait(state, [&] {
                return state->dispatch->wait_frame(
                    state->handle, &wait_info, &frame_state);
            });
            xrfg::bridge_flight_logger().end(
                wait_token,
                xrfg::BridgeFlightOperation::internal_wait_frame,
                wait_result,
                static_cast<std::uint64_t>(frame_state.predictedDisplayTime),
                static_cast<std::uint64_t>(frame_state.predictedDisplayPeriod),
                frame_state.shouldRender);
        }
        if (XR_FAILED(wait_result)) {
            std::scoped_lock lock(state->presenter_mutex);
            fail_pending_presenter_submissions_locked(*state, wait_result);
            state->presenter_condition.notify_all();
            break;
        }
        // DCS VR Control (0006): this slot's submission is timed from here;
        // see submission_tally. An adopted frame was waited by the
        // application, at a time this thread does not know.
        const auto wait_returned = std::chrono::steady_clock::now();
        const bool slot_timed = !adopted_frame_state.has_value();
        // DCS Control (0032): scanouts the runtime skipped, under adaptive
        // cadence; recorded after the lock.
        std::uint32_t cadence_skipped = 0;
        // DCS Control (0063): a display period replaced by a longer one,
        // recorded after the lock (presenter_transition 409).
        XrDuration period_rise_from = 0;
        XrDuration period_rise_to = 0;
        bool period_rise_measured = false;
        // DCS Control (0078): the runtime's latch changed (HandOverBlock),
        // recorded after the lock (presenter_transition 410).
        bool block_latch_changed = false;
        bool block_latched = false;
        std::uint32_t block_score = 0;
        xrfg::latency::Nanoseconds block_call = 0;

        {
            std::scoped_lock lock(state->presenter_mutex);
            // DCS Control (0078): the first synthetic handed over unwritten
            // in the cycle before this one, judged now that the runtime's
            // next wait says whether its slot was lost: its predicted
            // display time more than a period on, as cadence_skipped below,
            // with or without adaptive cadence.
            if (state->leader_block_pending) {
                state->leader_block_pending = false;
                bool slot_lost = false;
                if (state->presenter_last_predicted_valid &&
                    state->presenter_display_period > 0 &&
                    frame_state.predictedDisplayTime >
                        state->presenter_last_predicted_display) {
                    const XrDuration period = state->presenter_display_period;
                    const XrDuration advance = frame_state.predictedDisplayTime -
                        state->presenter_last_predicted_display;
                    slot_lost = advance < period * 8 &&
                        (advance + period / 2) / period > 1;
                }
                block_latch_changed = state->hand_over_block.observe(
                    state->leader_block_written,
                    state->leader_block_call,
                    slot_lost);
                block_latched = state->hand_over_block.latched;
                block_score = state->hand_over_block.score;
                block_call = state->leader_block_call;
                state->leader_lead_armed.store(
                    block_latched, std::memory_order_relaxed);
                // And, armed, a slot lost behind a held first synthetic is
                // a slot its frame missed, for adaptive control - in 2X's
                // shape only, as every other missed slot (below). The rule
                // of 0009 cannot see it on this runtime: it asks at the
                // next slot whether the output is written yet, and here the
                // next slot only comes once it is. A live flight (run 2a,
                // 2026-11-15, the lead in force): 30 fps at cadence 3 with
                // no slot lost, but at cadence 2, where the frame took 30 ms
                // from its release to its output and the most the lead can
                // give is about that, a slot was lost on a quarter of the
                // frames while 165 of 177 seconds counted none missed, and
                // cadence 2 was kept a third of the flight at 33-39 fps.
                if (block_latched && slot_lost && state->leader_block_written &&
                    state->leader_block_call >=
                        xrfg::latency::HandOverBlock::kHeldCall &&
                    state->adaptive_active.load() &&
                    state->frames_per_application_frame == 2) {
                    state->adaptive_missed_slots.fetch_add(1);
                }
            }
            // DCS Control (0032): a slot the runtime went past - its
            // predicted display time advancing by more than a period, judged
            // on the display's own - puts every frame still to go out a slot
            // later (cadence_slip). And at 1X the application's frame is the
            // only one a slot gets, so it is a missed slot: with a late
            // hand-over (below), the miss signal a full rate has.
            if (state->presenter_last_predicted_valid &&
                state->presenter_display_period > 0 &&
                state->cadence_running.load(std::memory_order_relaxed) &&
                frame_state.predictedDisplayTime >
                    state->presenter_last_predicted_display) {
                const XrDuration period = state->presenter_display_period;
                const XrDuration advance = frame_state.predictedDisplayTime -
                    state->presenter_last_predicted_display;
                if (advance < period * 8) {
                    const XrDuration slots = (advance + period / 2) / period;
                    cadence_skipped = slots > 1
                        ? static_cast<std::uint32_t>(slots - 1)
                        : 0U;
                }
                // DCS Control (0059): every frame told so far lands that
                // much later, as designed: not judged by the resync.
                if (cadence_skipped != 0) {
                    state->cadence_resync.settle(
                        static_cast<xrfg::latency::Nanoseconds>(
                            state->last_virtual_display_time));
                }
            }
            state->presenter_frame_state = frame_state;
            state->presenter_frame_state.next = nullptr;
            state->presenter_frame_state_valid = true;
            // One tick per presenter frame. The application's wait counts these
            // so that it is released once per pair rather than once per frame.
            ++state->presenter_frame_serial;
            // Lock the grid to the display the runtime is actually scanning
            // out on. One frame per period means consecutive waits advance
            // predictedDisplayTime by exactly one period; a repeat says two
            // submissions were aimed at one scanout and the grid is ahead, a
            // skip says a scanout went unfilled and it is behind. Correct by
            // a bounded fraction so a single odd prediction cannot jerk the
            // cadence, and only once the grid exists to be corrected.
            const XrDuration locked_period =
                state->presenter_display_period;
            if (state->presenter_last_predicted_valid &&
                state->presenter_schedule_valid && locked_period > 0) {
                const XrTime previous =
                    state->presenter_last_predicted_display;
                const XrTime current = frame_state.predictedDisplayTime;
                const XrDuration advance = current > previous
                    ? static_cast<XrDuration>(current - previous)
                    : 0;
                // A predicted time that did not move, or moved absurdly,
                // is the runtime not describing a new scanout - a session
                // transition, a frame it does not want rendered, a stall.
                // It is not evidence about this grid's phase, and treating
                // a repeat as proof the grid was early is what let the
                // deadline run away into the future.
                const bool usable_signal =
                    advance > 0 && advance < locked_period * 8;
                const std::int64_t slots = usable_signal
                    ? (advance + locked_period / 2) / locked_period
                    : 1;
                if (slots != 1 && !measured_pace_active(state)) {
                    const auto period_ns =
                        std::chrono::nanoseconds(locked_period);
                    // A repeated slot means the grid is early and must be
                    // pushed later; a skipped one means it is late. Step by a
                    // sixteenth of a period, which still walks out a whole slot
                    // in about a fifth of a second and cannot bunch a pair
                    // inside one scanout window on its own.
                    const auto step = period_ns / 16;
                    if (slots < 1) {
                        state->presenter_next_submit += step;
                        // Never let a correction put the deadline further
                        // out than one period. Every other path moves it
                        // later too, so without a ceiling the schedule can
                        // only walk forwards, and a presenter that keeps
                        // sleeping longer stops draining the queue the
                        // application is admitted against.
                        const auto ceiling =
                            std::chrono::steady_clock::now() + period_ns;
                        if (state->presenter_next_submit > ceiling) {
                            state->presenter_next_submit = ceiling;
                        }
                    } else {
                        state->presenter_next_submit -= step;
                    }
                }
            }
            state->presenter_last_predicted_display =
                frame_state.predictedDisplayTime;
            state->presenter_last_predicted_valid =
                frame_state.predictedDisplayTime > 0;
            // Keep the smallest plausible period seen, so a runtime that
            // inflates the value under load cannot inflate the pace with it.
            constexpr XrDuration kShortestCredibleDisplayPeriod = 2'000'000;
            constexpr XrDuration kLongestCredibleDisplayPeriod = 50'000'000;
            if (frame_state.predictedDisplayPeriod >=
                    kShortestCredibleDisplayPeriod &&
                frame_state.predictedDisplayPeriod <=
                    kLongestCredibleDisplayPeriod &&
                (state->presenter_display_period == 0 ||
                 frame_state.predictedDisplayPeriod <
                     state->presenter_display_period)) {
                state->presenter_display_period =
                    frame_state.predictedDisplayPeriod;
            }
            // And never longer than the headset's own scanout: the runtime
            // reports a throttled period as if it were the display's. The
            // grid paced to 27.8 ms on a 72 Hz headset that way, and the
            // presenter, running at 36, kept the throttle going.
            std::optional<xrfg::latency::Nanoseconds> credible_scanout; // 0063
            if (state->steamvr_delivery) {
                if (const auto scanout = state->steamvr_delivery->display_period();
                    scanout && scanout->count() >= kShortestCredibleDisplayPeriod &&
                    scanout->count() <= kLongestCredibleDisplayPeriod) {
                    credible_scanout = scanout->count();
                    if (state->presenter_display_period == 0 ||
                        scanout->count() < state->presenter_display_period) {
                        state->presenter_display_period = scanout->count();
                    }
                }
            }
            // DCS Control (0063): a longer period reported for ~90 waits in a
            // row (and measured, where SteamVR measures the scanout) is the
            // headset's refresh rate lowered: taken, and adaptive cadence's
            // told time and resync start over on it, as at a cadence start.
            // Applies with adaptive cadence off too (the presenter's pace).
            if (frame_state.predictedDisplayPeriod >= kShortestCredibleDisplayPeriod &&
                frame_state.predictedDisplayPeriod <= kLongestCredibleDisplayPeriod) {
                if (const auto risen = state->presenter_period_rise.observe(
                        static_cast<xrfg::latency::Nanoseconds>(state->presenter_display_period),
                        static_cast<xrfg::latency::Nanoseconds>(frame_state.predictedDisplayPeriod),
                        credible_scanout)) {
                    period_rise_from = state->presenter_display_period;
                    period_rise_to = static_cast<XrDuration>(*risen);
                    period_rise_measured = credible_scanout.has_value();
                    state->presenter_display_period = period_rise_to;
                    state->cadence_told_base = 0;
                    state->cadence_resync.reset();
                }
            } else {
                state->presenter_period_rise = {};
            }
        }
        state->presenter_condition.notify_all();
        // DCS Control (0063): presenter_transition 409, the display period
        // replaced by a longer one (DisplayPeriodRise): a the old (us), b the
        // new (us), c 1 when SteamVR's scanout measurement agreed, else 0.
        if (period_rise_to != 0) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                409,
                static_cast<std::uint64_t>(period_rise_from / 1000),
                static_cast<std::uint64_t>(period_rise_to / 1000),
                period_rise_measured ? 1U : 0U);
        }
        // DCS Control (0078): presenter_transition 410, the runtime's
        // xrEndFrame found to wait for a first synthetic's output and lose
        // its slot (b=1; the lead arms), or to return before it is written
        // after all (b=0; the lead goes back to zero). a the detector's
        // score, c the call that decided it (us). See
        // xrfg::latency::HandOverBlock.
        if (block_latch_changed) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                410,
                block_score,
                block_latched ? 1U : 0U,
                static_cast<std::uint64_t>(
                    std::max<xrfg::latency::Nanoseconds>(0, block_call) / 1000));
        }
        if (cadence_skipped != 0) {
            state->cadence_slip.fetch_add(cadence_skipped);
            if (state->adaptive_active.load() &&
                state->cadence_hold.load(std::memory_order_relaxed) == 1) {
                state->adaptive_missed_slots.fetch_add(cadence_skipped);
                state->cadence_missed_second.fetch_add(cadence_skipped);
            }
        }

        // A successful runtime wait supplies the virtual application timing,
        // but do not begin a frame until there is valid composition to submit.
        // This prevents an unsupported first application layer list from being
        // alternated with empty presenter frames while still allowing the
        // virtualized application to advance and enqueue that list.
        //
        // DCS VR Control (0006): nor a slot the late-frame skip re-presents,
        // which is not to wait for the application at all.
        // DCS Control (0059): at adaptive cadence's 1X, bounded where the
        // slot can re-present the last real frame instead
        // (cadence_one_deadline_armed_locked).
        bool one_deadline_passed = false;
        // DCS Control (0060): the deadline stood down for an idle
        // application (presenter_transition 408).
        bool one_idle_stood_down = false;
        std::uint64_t one_idle_us = 0;
        bool one_idle_ending = false;
        bool one_idle_teardown = false; // DCS Control (0061)
        {
            std::unique_lock lock(state->presenter_mutex);
            const auto composition_ready = [&] {
                return state->presenter_stop_requested ||
                       XR_FAILED(state->presenter_failure) ||
                       state->presenter_last_frame != nullptr ||
                       !state->presenter_submissions.empty() ||
                       late_skip_slot_due_locked(*state) ||
                       triple_depth_slot_due_locked(*state); // 0007
            };
            // DCS Control (0061): the 408 record re-arms on every entry to
            // 1X, and whenever the deadline arms (below). 0060 re-armed it
            // only on a deadline found armed after this wait, which a wait
            // that ends with a frame or past its deadline never leaves: one
            // 408 per session, none at its close (R113).
            {
                const std::uint32_t seen_level =
                    state->cadence_running.load(std::memory_order_relaxed)
                        ? state->cadence_hold.load(std::memory_order_relaxed)
                        : 0U;
                if (seen_level == 1 && state->cadence_one_idle_level != 1) {
                    state->cadence_one_idle_logged = false;
                }
                state->cadence_one_idle_level = seen_level;
            }
            const auto idle_since_us = [&]() -> std::uint64_t {
                const std::int64_t activity_ns =
                    state->application_end_activity_ns.load(std::memory_order_acquire);
                return activity_ns != 0
                    ? static_cast<std::uint64_t>(std::max<std::int64_t>(0,
                          std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                                  .count() - activity_ns) / 1000)
                    : 0U;
            };
            if (!composition_ready() && cadence_one_deadline_armed_locked(*state)) {
                state->cadence_one_idle_logged = false; // DCS Control (0061)
                const auto deadline = wait_returned + std::chrono::nanoseconds(
                    xrfg::latency::cadence_one_deadline(
                        static_cast<xrfg::latency::Nanoseconds>(
                            state->presenter_display_period)));
                if (state->presenter_one_timer == nullptr) {
                    state->presenter_one_timer = CreateWaitableTimerExW(
                        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                        TIMER_ALL_ACCESS);
                }
                if (state->presenter_frame_event == nullptr) {
                    state->presenter_frame_event =
                        CreateEventW(nullptr, FALSE, FALSE, nullptr);
                }
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<LONGLONG>(1,
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        deadline - std::chrono::steady_clock::now()).count() / 100);
                if (state->presenter_one_timer != nullptr &&
                    state->presenter_frame_event != nullptr &&
                    SetWaitableTimer(state->presenter_one_timer, &due, 0,
                        nullptr, nullptr, FALSE)) {
                    // Whichever comes first: a submission (the event, set
                    // under this lock, so none is lost between the test and
                    // the wait) or the deadline. Anything else the
                    // condition says (a stop, a failure) waits at most until
                    // the deadline.
                    const HANDLE handles[2] = {
                        state->presenter_frame_event, state->presenter_one_timer};
                    // Bounded on its own as well, a little past the deadline.
                    const DWORD bound_ms = static_cast<DWORD>(std::max<std::int64_t>(0,
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - std::chrono::steady_clock::now()).count()) + 2);
                    while (!composition_ready()) {
                        lock.unlock();
                        const DWORD woke = WaitForMultipleObjects(
                            2, handles, FALSE, bound_ms);
                        lock.lock();
                        // The event: a submission, or one set before this
                        // wait (tested again). Anything else is the deadline.
                        if (woke != WAIT_OBJECT_0) {
                            break;
                        }
                    }
                    static_cast<void>(CancelWaitableTimer(state->presenter_one_timer));
                    one_deadline_passed = !composition_ready() &&
                        cadence_one_deadline_armed_locked(*state);
                } else {
                    one_deadline_passed =
                        !state->presenter_condition.wait_until(
                            lock, deadline, composition_ready) &&
                        cadence_one_deadline_armed_locked(*state);
                }
            }
            // DCS Control (0060): the deadline stood down for an idle
            // application, recorded once until it arms again (408, after
            // the lock).
            if (!one_deadline_passed && state->cadence_running.load(std::memory_order_relaxed)) {
                if (cadence_one_deadline_armed_locked(*state)) {
                    state->cadence_one_idle_logged = false;
                } else if (!state->cadence_one_idle_logged && !composition_ready() &&
                           cadence_one_deadline_due_locked(*state) &&
                           cadence_application_idle_now(*state)) {
                    state->cadence_one_idle_logged = true;
                    one_idle_stood_down = true;
                    one_idle_us = idle_since_us(); // DCS Control (0061): shared
                    one_idle_ending =
                        state->application_session_ending.load(std::memory_order_relaxed);
                }
            }
            if (!one_deadline_passed) {
                state->presenter_condition.wait(lock, composition_ready);
            }
            // DCS Control (0061): the session's teardown ended this slot's
            // wait at 1X before the application counted idle (it closed
            // within the idle limit, the deadline still armed): the deadline
            // stands down for it, recorded once as well (408, c=2).
            if (!one_idle_stood_down && !state->cadence_one_idle_logged &&
                state->presenter_stop_requested &&
                state->cadence_running.load(std::memory_order_relaxed) &&
                state->cadence_hold.load(std::memory_order_relaxed) == 1 &&
                hold_repeat_locked(*state) != nullptr) {
                state->cadence_one_idle_logged = true;
                one_idle_stood_down = true;
                one_idle_teardown = true;
                one_idle_us = idle_since_us();
                one_idle_ending =
                    state->application_session_ending.load(std::memory_order_relaxed);
            }
        }
        // DCS Control (0060): presenter_transition 408, recorded when the
        // presenter's wait returns; see bridge_flight_logger.hpp.
        if (one_idle_stood_down) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                408,
                one_idle_us,
                static_cast<std::uint64_t>(state->presenter_display_period / 1000),
                // DCS Control (0061): 2 the teardown.
                one_idle_teardown ? 2U : one_idle_ending ? 1U : 0U);
        }

        XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
        const auto begin_token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::internal_begin_frame,
            handle_value(state->handle));
        const XrResult begin_result = with_runtime_entry(state, [&] {
            return state->dispatch->begin_frame(state->handle, &begin_info);
        });
        xrfg::bridge_flight_logger().end(
            begin_token,
            xrfg::BridgeFlightOperation::internal_begin_frame,
            begin_result,
            static_cast<std::uint64_t>(frame_state.predictedDisplayTime));
        if (XR_FAILED(begin_result)) {
            std::scoped_lock lock(state->presenter_mutex);
            fail_pending_presenter_submissions_locked(*state, begin_result);
            state->presenter_condition.notify_all();
            break;
        }

        // The pace runs here, inside the begun frame, rather than before the
        // cycle. A runtime measures an application frame between xrBeginFrame
        // and xrEndFrame; calling them back to back, as this loop did, gives
        // it a frame containing nothing - measured as 0.73 ms of CPU and
        // under a millisecond of GPU, while the real work costs 12 ms of
        // application rendering and 3.59 ms of synthesis outside the window.
        //
        // A scheduler told its client costs a millisecond has every reason to
        // ask for the frame late and to assume it will be ready. Holding the
        // frame open across the pace is what every ordinary application does
        // - begin, render, end - and lets the queue timestamps span the work
        // actually being done.
        //
        // DCS VR Control (0006): the pace's hold is deliberate, so it is not
        // counted against the submission's timing.
        const auto pace_started = std::chrono::steady_clock::now();
        pace_presenter_submission(state);
        const auto pace_hold = std::chrono::steady_clock::now() - pace_started;

        std::shared_ptr<PresenterSubmission> request;
        std::shared_ptr<GeneratedFrameEndInfo> repeated_frame;
        XrResult end_result = XR_ERROR_RUNTIME_FAILURE;
        std::uint32_t submitted_layer_count = 0;
        // Which half of the pair the presenter submitted, kept at this scope so
        // the flight record below can carry it.
        bool fresh_synthetic = false;
        // DCS VR Control (0006): whether this slot is the one a first
        // synthetic takes in 3X, whether the late-frame skip re-presented it,
        // and, if so, whether the first synthetic would have been ready.
        bool gen1_slot = false;
        bool skip_slot = false;
        bool skip_would_be_ready = false;
        // DCS Control (0078): this cycle hands a first synthetic over
        // unwritten where the lead may act (judged after the runtime's
        // xrEndFrame and its next wait), and a window of the lead that
        // closed, recorded after the lock (presenter_transition 411).
        bool leader_handed_unwritten = false;
        xrfg::latency::LeaderLead::Step lead_step{};
        // DCS VR Control (0007): this slot is the 3X deeper pipeline's one
        // re-presented slot.
        bool depth_slot = false;
        std::uint32_t depth_inserted = 0;
        std::uint32_t depth_slots = 0;
        // DCS Control (0029): a slot given back here, and how many this
        // session has given back, recorded after the lock.
        bool depth_given_back = false;
        std::uint32_t depth_given_total = 0;
        // DCS VR Control (0008): the display time correction rebased by a
        // slot taken: before, after and the mode, recorded after the lock.
        bool depth_rebased = false;
        xrfg::latency::Nanoseconds depth_correction_before = 0;
        xrfg::latency::Nanoseconds depth_correction_after = 0;
        std::size_t depth_correction_mode = 0;
        // Same, for the vsync lock. Recorded after presenter_mutex is released:
        // the presenter thread takes it every frame and logging under it has
        // deadlocked the layer twice.
        std::int64_t vsync_lock_correction = 0;
        std::int64_t vsync_lock_error_ns = 0;
        std::int64_t vsync_lock_offset_ns = 0;
        std::int64_t vsync_lock_cost_us = 0;
        bool pending_vsync_lock = false;
        // When the downstream xrEndFrame was entered, so the call means below
        // can record how long the runtime held this submission.
        auto downstream_end_started = std::chrono::steady_clock::now();
        {
            // Do not let the application release a newer private output while
            // the runtime is resolving the previous handle's last image.
            std::scoped_lock content_lock(state->presenter_content_mutex);
            // The deeper pipeline's depth, enforced where it lives: on the
            // presentation side. A synthetic is not handed over until its pair
            // has been queued for a whole display period, so it always goes
            // out one grid point later than the earliest one it could have
            // taken, and synthesis always has at least a period to finish.
            // That is the pipeline's whole contract - one period of latency
            // for one period of synthesis - and it holds whether the
            // application arrives early or late in the period.
            //
            // Measured before this existed, depth was only ever a side effect
            // of when the application happened to be released, and on a title
            // the layer was not holding back there was none: on MSFS 2024 a
            // pair's synthesis finished about 18.5 ms after the pair was ready
            // while its synthetic was handed over at 10.6 ms, and 81.6% of
            // them went downstream before their pixels existed.
            //
            // Only a synthetic is held. The real frame behind it follows a
            // grid point later as it always has, and a prime or a borrowed
            // frame has nothing to wait for. Holding shows a repeat for one
            // slot - once, when the phase is first established, because a
            // queue that is a slot deeper stays a slot deeper: the next pair
            // arrives a pair later and finds the previous real frame still in
            // front of it.
            //
            // A period of age is counted from the application's xrEndFrame,
            // which is CPU time. Synthesis cannot start until the GPU has
            // finished the frame that call submitted, and on a title at the
            // edge of the GPU the CPU runs up to a frame ahead of it - so a
            // synthetic can be a period old and still not exist. Handed over
            // then, the compositor repeats the previous frame, and the real
            // frame a slot later is ready, so the synthetic is never shown at
            // all. The same hold therefore also waits for its output to have
            // been written. That costs nothing the compositor was not about to
            // cost anyway - the slot shows a repeat either way - and it keeps
            // the synthetic for the next slot instead of losing it. It deepens
            // the queue by a slot, once, for the same reason the age hold
            // does; the admission bound stops it going further.
            //
            // Bounded, because a fence that never signals must not hold the
            // presenter: past kReadinessHoldPeriods of age the synthetic goes
            // down regardless, as it did before the check existed.
            constexpr std::int64_t kReadinessHoldPeriods = 3;
            const auto pop_now = std::chrono::steady_clock::now();
            std::int64_t held_age_ns = -1;
            std::uint64_t held_sequence = 0;
            std::int64_t held_reason = 0;
            // DCS Control (0050): a 406 held for 401's reason.
            bool held_not_written = false;
            // 3X release delay, recorded after the lock.
            TripleReleaseReport release_report{};
            // DCS VR Control: slots this cycle missed (adaptive 2X/3X), and a
            // display time correction step, both recorded after the lock.
            std::uint32_t missed_slots = 0;
            xrfg::latency::DisplayTimeStep display_time_step{};
            std::size_t display_time_mode = 0;
            // DCS Control (0048): the real frame taken for this slot, for its
            // frame_slot record after the lock: its frame record, the slot's
            // display time less the one it was told, and the period.
            std::uint64_t frame_slot_record = 0;
            std::int64_t frame_slot_residual_ns = 0;
            std::int64_t frame_slot_period_ns = 0;
            // DCS Control (0059): a 1X slot re-presented at its deadline
            // (407), and a move of adaptive cadence's told-time offset, both
            // recorded after the lock.
            bool one_repeat = false;
            std::uint64_t one_repeat_epoch = 0;
            std::int64_t resync_moved = 0;
            std::uint32_t resync_level = 0;
            std::int64_t resync_offset = 0;
            std::uint32_t resync_moves = 0;
            // DCS Control (0060): the common part's back-off level and the
            // runs its hold dropped so far.
            std::uint32_t resync_backoff = 0;
            std::uint32_t resync_held = 0;
            // DCS Control (0061): a move a level's hold blocked (periods 0:
            // none), for adaptive_switch result=15.
            xrfg::latency::CadenceTimeResync::BlockedMove resync_blocked{};
            // DCS VR Control (0006): how long after its slot's wait this goes
            // out, less the pace's own hold; and the late-frame skip's part in
            // this slot, all decided under the lock and acted on after it.
            const auto wait_to_pop = std::chrono::duration_cast<
                std::chrono::nanoseconds>(pop_now - wait_returned - pace_hold);
            std::shared_ptr<PresenterSubmission> dropped_leader;
            {
                std::scoped_lock lock(state->presenter_mutex);
                // The boundary the application's release is steered against;
                // see application_completion_phase.
                state->presenter_pop_at = pop_now;
                // Off SteamVR, 3X: whether this slot is a first synthetic's
                // and is judged for the release delay; see triple_release.
                // DCS VR Control (0007): the deeper pipeline's slot first: it
                // is no first synthetic's, so it judges nothing and leaves the
                // leader due for the next one.
                depth_slot = !state->presenter_stop_requested &&
                    triple_depth_slot_due_locked(*state);
                if (depth_slot) {
                    const bool taken = state->triple_depth.take(true, true, true);
                    depth_inserted = state->triple_depth.inserted;
                    depth_slots = state->triple_depth.slots;
                    // DCS VR Control (0008): every real frame from here lands
                    // a period later. The correction moves to the shape keyed
                    // by the slots now taken (its learned value, or one period
                    // more) and settles, rather than measuring the queue's
                    // frames told under the old value and taking two windows
                    // to find the period on its own.
                    if (taken && state->display_time_correction_enabled) {
                        depth_rebased = true;
                        depth_correction_before =
                            state->display_time_corrector.correction;
                        depth_correction_mode = xrfg::latency::display_time_mode(
                            state->frames_per_application_frame,
                            state->deep_pipeline,
                            depth_slots);
                        depth_correction_after =
                            xrfg::latency::rebase_display_time_for_depth(
                                state->display_time_corrector,
                                depth_correction_mode,
                                1,
                                static_cast<xrfg::latency::Nanoseconds>(
                                    state->presenter_display_period));
                    }
                }
                const bool judge_leader = !depth_slot &&
                    state->triple_leader_due &&
                    state->frames_per_application_frame > 2 &&
                    !state->dispatch->steamvr_runtime;
                if (!depth_slot) {
                    state->triple_leader_due = false;
                }
                // DCS VR Control (0006): the slot after a real frame, in 3X,
                // is the one a first synthetic takes.
                gen1_slot = state->presenter_previous_real &&
                    state->frames_per_application_frame > 2;
                // A first synthetic whose slot the late-frame skip has
                // already re-presented - its frame was prepared just before
                // the skip engaged - is dropped rather than shown a slot late,
                // which would put every later frame a slot behind. Its images
                // are released and its deferred copy queued below.
                if (state->presenter_skip_slot_consumed &&
                    !state->presenter_stop_requested &&
                    !state->presenter_submissions.empty()) {
                    const auto& front = state->presenter_submissions.front();
                    if (front->owned_frame && front->owned_frame->synthetic &&
                        front->owned_frame->leads_frame &&
                        !front->owned_frame->skip_led) {
                        dropped_leader = front;
                        state->presenter_submissions.pop_front();
                    }
                }
                state->presenter_skip_slot_consumed = false;
                // DCS Control (0029): the deeper pipeline gives a slot back
                // (xrfg::latency::TripleDepth::give_back), the reverse of the
                // re-presented slot that took it: at a first synthetic's
                // slot that first synthetic is dropped, as above, and its
                // second synthetic, already written, takes the slot - every
                // later frame goes out a period sooner. Never under the
                // late-frame skip.
                if (!depth_slot && gen1_slot && dropped_leader == nullptr &&
                    state->triple_depth.shrink_pending &&
                    !state->presenter_stop_requested &&
                    !state->late_skip_active.load() &&
                    state->triple_depth.give_back(
                        triple_depth_drop_safe_locked(*state))) {
                    dropped_leader = state->presenter_submissions.front();
                    state->presenter_submissions.pop_front();
                    depth_given_back = true;
                    depth_slots = state->triple_depth.slots;
                    depth_given_total = state->triple_depth.given_back;
                    // Every real frame from here lands a period sooner: the
                    // display time correction moves to the shape keyed by
                    // the slots left, as a slot taken moves it (0008).
                    if (state->display_time_correction_enabled) {
                        depth_rebased = true;
                        depth_correction_before =
                            state->display_time_corrector.correction;
                        depth_correction_mode = xrfg::latency::display_time_mode(
                            state->frames_per_application_frame,
                            state->deep_pipeline,
                            depth_slots);
                        depth_correction_after =
                            xrfg::latency::rebase_display_time_for_depth(
                                state->display_time_corrector,
                                depth_correction_mode,
                                -1,
                                static_cast<xrfg::latency::Nanoseconds>(
                                    state->presenter_display_period));
                    }
                }
                // DCS VR Control (0009): the first synthetic handed over
                // unwritten at the previous slot, judged now.
                if (!state->unwritten_leader_ready.empty()) {
                    bool written = true;
                    for (const auto& [fence, value] : state->unwritten_leader_ready) {
                        if (fence == nullptr || value == 0) {
                            continue;
                        }
                        const std::uint64_t completed = fence->GetCompletedValue();
                        if (completed != std::numeric_limits<std::uint64_t>::max() &&
                            completed < value) {
                            written = false;
                        }
                    }
                    state->unwritten_leader_ready.clear();
                    if (!written) {
                        ++missed_slots;
                    }
                }
                if (depth_slot) {
                    // DCS VR Control (0007): re-presented on time, nothing
                    // popped; the first synthetic waiting takes the next slot.
                    repeated_frame = triple_depth_repeat_locked(*state);
                } else if (!state->presenter_stop_requested &&
                    late_skip_slot_due_locked(*state)) {
                    // DCS VR Control (0006): re-presented on time. Nothing
                    // is popped: the frame's synthetic, if it is here
                    // already, takes the next slot - its own.
                    skip_slot = true;
                    repeated_frame = state->presenter_skip_repeat;
                    if (!state->presenter_submissions.empty()) {
                        const auto& front = state->presenter_submissions.front();
                        // Made at the same point in the GPU's work as the
                        // first synthetic would have been: written now, the
                        // first would have made this slot.
                        skip_would_be_ready = front->owned_frame &&
                            front->owned_frame->skip_led &&
                            synthetic_output_ready(*front->owned_frame);
                    }
                } else if (!state->presenter_stop_requested &&
                    !state->presenter_submissions.empty()) {
                    const auto& front = state->presenter_submissions.front();
                    const auto age = pop_now - front->queued_at;
                    const auto period = std::chrono::nanoseconds(
                        static_cast<std::int64_t>(
                            state->presenter_display_period));
                    // DCS VR Control (0007): 2X's deeper pipeline only; 3X's
                    // takes its depth from one re-presented slot instead.
                    const bool holdable_synthetic = state->deep_pipeline &&
                        state->frames_per_application_frame <= 2 &&
                        period > std::chrono::nanoseconds::zero() &&
                        front->owned_frame && front->owned_frame->synthetic;
                    const bool too_young = holdable_synthetic && age < period;
                    const bool not_written = holdable_synthetic &&
                        !too_young &&
                        age < period * kReadinessHoldPeriods &&
                        !synthetic_output_ready(*front->owned_frame);
                    // A hold shows the previous frame for a slot, so it needs a
                    // previous frame to show. A pipelined application gets
                    // none - its frames may name handles it destroys as soon
                    // as its xrEndFrame returns, so the presenter never keeps
                    // one - and neither does a presenter that has not
                    // submitted yet. Held there, the slot went down with no
                    // layers, and SteamVR shows black for that: measured on
                    // MSFS 2024, 31 of 32 empty submissions in one run were
                    // holds, and each was a black flash in the headset.
                    //
                    // So with nothing to repeat, hand the synthetic over now.
                    // The runtime judges whether it is finished by the
                    // binding queue, which waits for its synthesis, so an
                    // unwritten one is treated as not ready and the
                    // compositor keeps showing the previous image, reprojected,
                    // instead of black. What this gives up is the slot of
                    // depth the hold would have bought, for this frame only.
                    // DCS Control (0050): or the late-frame skip's copy of
                    // the last real frame, under `[ofxr]
                    // pipelined_deep_hold` (hold_repeat_locked): recorded as
                    // 406, and marked in flight until it has gone out, so no
                    // capture takes its private slot meanwhile.
                    const std::shared_ptr<GeneratedFrameEndInfo> hold_repeat =
                        (too_young || not_written)
                        ? hold_repeat_locked(*state)
                        : nullptr;
                    const bool can_hold = hold_repeat != nullptr;
                    if ((too_young || not_written) && can_hold) {
                        held_age_ns = std::chrono::duration_cast<
                            std::chrono::nanoseconds>(age).count();
                        held_sequence = front->sequence;
                        held_reason = too_young ? 400 : 401;
                        if (hold_repeat != state->presenter_last_frame) {
                            held_reason = 406;
                            held_not_written = not_written;
                            state->hold_repeat_in_flight =
                                hold_repeat->capture_epoch;
                        }
                        repeated_frame = hold_repeat;
                        // A synthetic not written a period after it was
                        // queued is a slot the application missed.
                        missed_slots += not_written ? 1U : 0U;
                    } else {
                        if (too_young || not_written) {
                            // Recorded below as 402: would have held.
                            // DCS Control (0038): 402 for one too young
                            // (would have held for depth, 400), 405 for one
                            // not written (would have held for it, 401).
                            held_age_ns = std::chrono::duration_cast<
                                std::chrono::nanoseconds>(age).count();
                            held_sequence = front->sequence;
                            held_reason = too_young ? 402 : 405;
                        }
                        request = front;
                        state->presenter_submissions.pop_front();
                        const bool leader = request->owned_frame &&
                            request->owned_frame->leads_frame;
                        const bool leader_written = leader &&
                            synthetic_output_ready(*request->owned_frame);
                        // DCS Control (0078): at the shallow depth in 2X's
                        // shape, off SteamVR. Unwritten, what the runtime's
                        // xrEndFrame does with it is evidence
                        // (HandOverBlock); and once the lead is armed the
                        // frame carries a LeadReadiness, whose time against
                        // this hand-over is the lead's sample.
                        if (leader && state->leader_lead_enabled &&
                            !state->deep_pipeline &&
                            state->frames_per_application_frame == 2) {
                            // DCS Control (0079): or taken as such (tests).
                            leader_handed_unwritten = !leader_written ||
                                state->test_leader_unwritten;
                            if (request->owned_frame->lead_readiness) {
                                state->leader_hand_overs.push_back(
                                    SessionState::LeaderHandOver{
                                        request->owned_frame->lead_readiness,
                                        steady_nanoseconds(pop_now)});
                                // Never more than a few: one a frame, taken
                                // off as its output's time arrives.
                                while (state->leader_hand_overs.size() > 8) {
                                    state->leader_hand_overs.pop_front();
                                }
                            }
                        }
                        // A first synthetic handed over unwritten: the
                        // runtime may still see it in time, but it is the
                        // application's frame arriving late all the same.
                        // Only where its readiness is known at all.
                        // DCS VR Control (0009): judged at the next slot,
                        // not here. The runtime waits for it on the
                        // layer's queue and shows it if it is written in
                        // time: a live flight's 2X probes counted every
                        // such hand-over (written 5-10 ms after it) as a
                        // missed slot and failed in 0.7 s while the
                        // headset missed no frame. One still unwritten a
                        // slot later did miss its own.
                        if (leader && !leader_written) {
                            state->unwritten_leader_ready.clear();
                            for (const auto& ready :
                                 request->owned_frame->synthetic_ready) {
                                state->unwritten_leader_ready.emplace_back(
                                    ready.fence, ready.value);
                            }
                        }
                        // 3X release delay; see triple_release.
                        if (state->frames_per_application_frame > 2 &&
                            request->owned_frame) {
                            if (leader) {
                                if (!leader_written) {
                                    ++state->triple_release.window_unwritten;
                                }
                                // DCS VR Control (0004): off SteamVR the
                                // hand-over is stamped and the frame's slack
                                // reported once its writing is known too;
                                // see LeadReadiness.
                                const auto& lead =
                                    request->owned_frame->lead_readiness;
                                if (judge_leader && lead) {
                                    // DCS VR Control (0006): handed over
                                    // late is late however early it was
                                    // written.
                                    lead->wait_to_handed_ns = slot_timed
                                        ? std::max<std::int64_t>(
                                              0, wait_to_pop.count())
                                        : 0;
                                    lead->handed_ns =
                                        steady_nanoseconds(pop_now);
                                    report_lead_slack(
                                        *lead, state->triple_slack_sink);
                                }
                            } else if (!request->owned_frame->synthetic) {
                                // A real frame is going out, so the next
                                // hand-over is a first synthetic. SteamVR's
                                // pace looks at it the margin before that;
                                // elsewhere it is judged at its own slot.
                                // DCS VR Control (0008): once a slot is
                                // actually taken, not merely configured.
                                if (state->dispatch->steamvr_runtime &&
                                    state->deep_pipeline &&
                                    state->triple_depth.slots > 0) {
                                    // DCS VR Control (0007): with the deeper
                                    // pipeline the look is taken here, a
                                    // period before the first synthetic's
                                    // hand-over rather than the margin, so
                                    // the release delay keeps that period
                                    // in hand.
                                    observe_triple_release(
                                        *state, triple_leader_ready(*state),
                                        &release_report);
                                } else if (state->dispatch->steamvr_runtime) {
                                    state->triple_release_probe_due = true;
                                } else {
                                    state->triple_leader_due = true;
                                }
                            }
                        }
                        // DCS VR Control: where the application's real frame
                        // lands against the display time it was told; see
                        // display_time_corrector. A synthetic says nothing,
                        // and neither does a frame the runtime will not show.
                        const XrFrameEndInfo* real_info =
                            request->owned_frame
                                ? (request->owned_frame->synthetic
                                       ? nullptr
                                       : &request->owned_frame->info)
                                : request->borrowed_frame;
                        // DCS Control (0048): the same residual, for the
                        // frame_slot record, whatever the correction does.
                        if (real_info != nullptr && request->frame_record != 0 &&
                            real_info->displayTime > 0 &&
                            frame_state.predictedDisplayTime > 0) {
                            frame_slot_record = request->frame_record;
                            frame_slot_residual_ns = static_cast<std::int64_t>(
                                frame_state.predictedDisplayTime -
                                real_info->displayTime);
                            frame_slot_period_ns = static_cast<std::int64_t>(
                                state->presenter_display_period);
                        }
                        // DCS Control (0059): adaptive cadence's told time,
                        // resynchronised on where its real frames land
                        // (xrfg::latency::CadenceTimeResync).
                        if (real_info != nullptr && request->owned_frame &&
                            request->owned_frame->cadence_frames != 0 &&
                            state->cadence_running.load(std::memory_order_relaxed) &&
                            frame_state.shouldRender == XR_TRUE &&
                            real_info->displayTime > 0 &&
                            frame_state.predictedDisplayTime > 0 &&
                            state->presenter_display_period > 0) {
                            const std::uint32_t frames =
                                request->owned_frame->cadence_frames;
                            resync_moved = state->cadence_resync.observe(
                                frames,
                                static_cast<xrfg::latency::Nanoseconds>(
                                    real_info->displayTime),
                                static_cast<xrfg::latency::Nanoseconds>(
                                    frame_state.predictedDisplayTime -
                                    real_info->displayTime),
                                static_cast<xrfg::latency::Nanoseconds>(
                                    state->presenter_display_period),
                                static_cast<xrfg::latency::Nanoseconds>(
                                    state->last_virtual_display_time),
                                // DCS Control (0063): the offset it was told with.
                                request->owned_frame->cadence_resync_periods);
                            // DCS Control (0061): the level is the frame's
                            // cadence (1, 2 or 3), each with its own offset
                            // and back-off.
                            const std::size_t resync_index =
                                xrfg::latency::CadenceTimeResync::level_index(frames);
                            if (resync_moved != 0) {
                                resync_level = static_cast<std::uint32_t>(resync_index + 1);
                                resync_offset =
                                    state->cadence_resync.periods_for(frames);
                                // DCS Control (0062): the level's own moves.
                                resync_moves =
                                    state->cadence_resync.level_moves[resync_index];
                                resync_backoff = state->cadence_resync.backoff[resync_index]; // 0060
                                resync_held = state->cadence_resync.held;
                            }
                            // DCS Control (0061): a move the level's hold
                            // blocked, recorded after the lock (result=15).
                            resync_blocked = state->cadence_resync.blocked;
                        }
                        if (real_info != nullptr &&
                            state->display_time_correction_enabled &&
                            frame_state.shouldRender == XR_TRUE &&
                            real_info->displayTime > 0 &&
                            frame_state.predictedDisplayTime > 0) {
                            display_time_step =
                                xrfg::latency::observe_presented(
                                    state->display_time_corrector,
                                    static_cast<xrfg::latency::Nanoseconds>(
                                        frame_state.predictedDisplayTime -
                                        real_info->displayTime),
                                    static_cast<xrfg::latency::Nanoseconds>(
                                        state->presenter_display_period));
                            display_time_mode =
                                state->display_time_corrector.mode;
                        }
                    }
                } else if (!state->presenter_stop_requested) {
                    repeated_frame = state->presenter_last_frame;
                    // DCS Control (0059): adaptive cadence's 1X past its
                    // deadline: the last real frame again (the 2X hold's
                    // copy, marked in flight as 406 marks it), and the
                    // application's frame takes the next slot.
                    if (repeated_frame == nullptr && one_deadline_passed) {
                        if (auto repeat = hold_repeat_locked(*state)) {
                            one_repeat = true;
                            one_repeat_epoch = repeat->capture_epoch;
                            state->hold_repeat_in_flight = repeat->capture_epoch;
                            repeated_frame = std::move(repeat);
                        }
                    }
                    // The slot came with nothing queued: the application
                    // missed it. In 3X off SteamVR, judged as the first
                    // synthetic's when it was the one due.
                    if (repeated_frame != nullptr) {
                        ++missed_slots;
                    }
                    if (judge_leader) {
                        report_triple_slot_missed(*state);
                    }
                }
                // DCS VR Control (0006): the skip is on and this was its
                // slot, but there was no frame it could safely re-present.
                if (gen1_slot && !skip_slot && !depth_slot &&
                    state->late_skip_active.load() &&
                    state->presenter_skip_repeat == nullptr) {
                    ++state->skip_unavailable_second;
                }
                // DCS VR Control (0004): whatever slack has been reported,
                // judged now. Off SteamVR, 3X only.
                if (state->frames_per_application_frame > 2 &&
                    !state->dispatch->steamvr_runtime) {
                    drain_triple_slack(*state, &release_report);
                }
                // DCS Control (0078): the first synthetics handed over whose
                // output's time has arrived since (the readiness probe's
                // thread stamps it), each one sample of the lead: written
                // less handed over. One whose output never came (the probe
                // gives a frame up after a second) is dropped.
                if (state->leader_lead_enabled) {
                    const bool armed = state->hand_over_block.latched &&
                        !state->deep_pipeline &&
                        state->frames_per_application_frame == 2;
                    const auto period = static_cast<xrfg::latency::Nanoseconds>(
                        state->presenter_display_period);
                    const std::uint32_t most_frames =
                        state->cadence_running.load(std::memory_order_relaxed)
                            ? 3U
                            : 2U;
                    const xrfg::latency::Nanoseconds now_ns =
                        steady_nanoseconds(pop_now);
                    while (!state->leader_hand_overs.empty()) {
                        const auto& handed = state->leader_hand_overs.front();
                        const std::int64_t ready = handed.lead
                            ? handed.lead->ready_ns.load()
                            : -1;
                        if (ready >= 0) {
                            const auto step = state->leader_lead.observe(
                                ready - handed.handed_ns,
                                period,
                                most_frames,
                                armed);
                            if (step.closed) {
                                lead_step = step;
                            }
                        } else if (handed.lead &&
                                   now_ns - handed.handed_ns <
                                       xrfg::latency::kSecond) {
                            break;
                        }
                        state->leader_hand_overs.pop_front();
                    }
                    // Disarmed (the runtime returned before the output was
                    // written after all, or the shape changed) with a lead
                    // still in force and no frame left to say so.
                    if (!armed && state->leader_lead.lead != 0) {
                        lead_step = state->leader_lead.observe(0, 0, 0, false);
                    }
                }
            }
            // Fed to adaptive control in 2X only. In 3X a missed slot is the
            // release delay probing its ceiling (see triple_release) far more
            // often than the application running out of time, and the
            // application's own time is what the work samples measure.
            if (missed_slots != 0 && state->adaptive_active.load() &&
                state->frames_per_application_frame == 2) {
                state->adaptive_missed_slots.fetch_add(missed_slots);
            }
            // DCS Control (0059): a 1X slot re-presented at its deadline is
            // one 1X missed (adaptive_throughput result=6), and recorded:
            // presenter_transition 407, a= how long after the slot's wait it
            // went (us), b= the display period (us), c= the capture epoch of
            // the frame re-presented.
            if (one_repeat) {
                if (state->adaptive_active.load()) {
                    state->cadence_missed_second.fetch_add(1);
                }
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_transition,
                    407,
                    static_cast<std::uint64_t>(
                        std::max<std::int64_t>(0, wait_to_pop.count()) / 1000),
                    static_cast<std::uint64_t>(
                        state->presenter_display_period / 1000),
                    one_repeat_epoch);
            }
            // DCS Control (0059): adaptive_switch result=14, adaptive
            // cadence's told time resynchronised; see bridge_flight_logger.hpp.
            if (resync_moved != 0) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_switch,
                    14,
                    resync_level,
                    xrfg::latency::resync_record_signed(resync_moved),
                    // DCS Control (0063): packed by resync_record_c, the
                    // move count saturating at 0xFFFF (it wrapped before).
                    xrfg::latency::resync_record_c(
                        resync_offset, resync_moves, resync_backoff, resync_held));
            }
            // DCS Control (0061): adaptive_switch result=15, a move a level's
            // hysteresis blocked (rate-limited in CadenceTimeResync::observe);
            // see bridge_flight_logger.hpp.
            if (resync_blocked.periods != 0) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_switch,
                    15,
                    static_cast<std::uint64_t>(resync_blocked.level + 1),
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(resync_blocked.periods))),
                    static_cast<std::uint64_t>(std::min<std::uint32_t>(resync_blocked.backoff, 0xFFU)) |
                        (static_cast<std::uint64_t>(std::min<std::uint32_t>(resync_blocked.count, 0xFFFFU)) << 8) |
                        // DCS Control (0062): the hold in ms, bits 24-47
                        // (0061's 16 bits stopped at 65 s; it reaches 120).
                        (static_cast<std::uint64_t>(std::min<xrfg::latency::Nanoseconds>(
                             resync_blocked.hold / xrfg::latency::kMillisecond, 0xFFFFFF)) << 24));
            }
            // DCS Control (0048): the frame_slot record; see
            // BridgeFlightOperation::frame_slot.
            if (frame_slot_record != 0) {
                const std::int64_t taken = frame_record_counter();
                const std::int64_t residual = frame_slot_residual_ns;
                const std::uint64_t size_us = std::min<std::uint64_t>(
                    static_cast<std::uint64_t>(residual < 0 ? -residual : residual) / 1000,
                    0xFFFFFFFFULL);
                // DCS Control (0059): whole periods with a threshold of 0.75
                // and a half rounded down (xrfg::latency::residual_periods),
                // not rounded half up: half a period is not one late.
                std::uint64_t periods_late = 0;
                if (residual > 0 && frame_slot_period_ns > 0) {
                    periods_late = std::min<std::uint64_t>(
                        static_cast<std::uint64_t>(xrfg::latency::residual_periods(
                            residual, frame_slot_period_ns)),
                        255);
                }
                xrfg::bridge_flight_logger().timed_event(
                    xrfg::BridgeFlightOperation::frame_slot,
                    static_cast<std::int64_t>(frame_slot_record),
                    slot_timed
                        ? static_cast<std::uint64_t>(
                              std::max<std::int64_t>(0, wait_to_pop.count()) / 1000)
                        : 0,
                    size_us | (residual < 0 ? (1ULL << 32) : 0) | (periods_late << 40),
                    static_cast<std::uint64_t>(
                        std::max<std::int64_t>(0, frame_slot_period_ns) / 1000),
                    static_cast<std::uint64_t>(taken));
            }
            if (display_time_step.changed) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::display_time_correction,
                    display_time_step.median / 1000,
                    static_cast<std::uint64_t>(display_time_step.before / 1000),
                    static_cast<std::uint64_t>(display_time_step.after / 1000),
                    display_time_mode);
            }
            // Recorded outside presenter_mutex, which the application waits
            // on. result=400: a synthetic held for the pipeline's depth;
            // 401: held because its output had not been written yet; 402: one
            // of those, handed over anyway because there was no frame to
            // repeat. a is its age in microseconds, b the display period in
            // microseconds, c its sequence.
            // DCS Control (0038): 402 is now the first of those only (too
            // young: younger than a display period, written or not); 405 the
            // second (a period old or more and still not written), handed
            // over anyway. Same a, b, c.
            log_triple_release(release_report);
            // DCS Control (0078): result=411, a window of the lead closed
            // (thirty first synthetics): a= the lead now in force (us), b=
            // the window's second-highest lateness, written less handed
            // over (us, signed: two's complement), c= what it did
            // (xrfg::latency::LeaderLead::Reason: 0 held, 1 raised, 2
            // lowered, 3 a raise taken back, 4 disarmed).
            if (lead_step.closed) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_transition,
                    411,
                    static_cast<std::uint64_t>(lead_step.lead / 1000),
                    static_cast<std::uint64_t>(lead_step.high / 1000),
                    static_cast<std::uint64_t>(lead_step.reason));
            }
            // DCS VR Control (0007): result=403, a slot the 3X deeper
            // pipeline re-presented to deepen itself. a= the slots now in
            // force in this shape (1, then 2 at most), b= the display period
            // in microseconds, c= how many this session has made.
            if (depth_slot) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_transition,
                    403,
                    depth_slots,
                    static_cast<std::uint64_t>(
                        state->presenter_display_period / 1000),
                    depth_inserted);
            }
            // DCS Control (0029): result=404, a slot the 3X deeper pipeline
            // gave back by dropping a written first synthetic. a= the slots
            // now in force, b= the display period in microseconds, c= how
            // many this session has given back.
            if (depth_given_back) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_transition,
                    404,
                    depth_slots,
                    static_cast<std::uint64_t>(
                        state->presenter_display_period / 1000),
                    depth_given_total);
            }
            // DCS VR Control (0008): result 0 (rebased, not measured), as a
            // switch records it; c= the mode now keyed (3: one slot, 4: two).
            if (depth_rebased) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::display_time_correction,
                    0,
                    static_cast<std::uint64_t>(depth_correction_before / 1000),
                    static_cast<std::uint64_t>(depth_correction_after / 1000),
                    depth_correction_mode);
            }
            // DCS Control (0050): 406, held with the late-frame skip's copy;
            // b's bit 32 set for 401's reason.
            if (held_age_ns >= 0) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_transition,
                    held_reason,
                    static_cast<std::uint64_t>(held_age_ns / 1000),
                    (static_cast<std::uint64_t>(
                         state->presenter_display_period / 1000) &
                     0xFFFFFFFFULL) |
                        (held_not_written ? (1ULL << 32) : 0ULL),
                    held_sequence);
            }
            // DCS VR Control (0006): a dropped first synthetic still owns its
            // private images and, where the copy is deferred, its real frame's
            // current copy: release the one and queue the other now, ahead of
            // that real frame, as its hand-over would have. Then it is done.
            if (dropped_leader) {
                run_private_releases(
                    state.get(), dropped_leader->owned_frame->pending_releases);
                for (const auto& pending :
                     dropped_leader->owned_frame->pending_current_copies) {
                    if (pending.synthesizer) {
                        static_cast<void>(
                            pending.synthesizer->flush_current_copy(
                                state->d3d12_synthesis_queue
                                    ? runtime_queue(*state)
                                    : nullptr,
                                pending.fence_value));
                    }
                }
                {
                    std::scoped_lock lock(state->presenter_mutex);
                    dropped_leader->result = XR_SUCCESS;
                    dropped_leader->completed = true;
                    if (state->outstanding_presenter_submissions != 0) {
                        --state->outstanding_presenter_submissions;
                    }
                }
                state->presenter_condition.notify_all();
                // DCS Control (0029): a slot given back is recorded as 404.
                if (!depth_given_back) {
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::submission_timing,
                        4,
                        dropped_leader->sequence,
                        0,
                        0);
                }
            }
            // A fresh frame whose images were left acquired: join the
            // application's queue to synthesis and hand them to the runtime
            // now, immediately before the frame that names them goes down.
            // Outside presenter_mutex, because this calls into the runtime.
            // Never for a repeat - its images were released when it first
            // went down, and the slot may have been reacquired since.
            if (request && request->owned_frame) {
                const bool joined =
                    !request->owned_frame->pending_releases.empty() &&
                    state->d3d12_synthesis_queue != nullptr;
                run_private_releases(
                    state.get(), request->owned_frame->pending_releases);
                if (joined) {
                    signal_join_probe(
                        state.get(),
                        913,
                        request->sequence,
                        request->owned_frame->synthetic ? 2u : 1u);
                }
            }

            const XrFrameEndInfo* source = request
                ? request->owned_frame
                    ? &request->owned_frame->info
                    : request->borrowed_frame
                : repeated_frame
                    ? &repeated_frame->info
                    : nullptr;
            XrFrameEndInfo submitted{XR_TYPE_FRAME_END_INFO};
            if (source != nullptr) {
                submitted = *source;
                submitted.next = nullptr;
                submitted.displayTime = frame_state.predictedDisplayTime;
            } else {
                submitted.displayTime = frame_state.predictedDisplayTime;
                submitted.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            }
            if (frame_state.shouldRender == XR_FALSE) {
                submitted.layerCount = 0;
                submitted.layers = nullptr;
            }
            submitted_layer_count = submitted.layerCount;
            const auto end_token = xrfg::bridge_flight_logger().begin(
                xrfg::BridgeFlightOperation::internal_end_frame,
                handle_value(state->handle),
                static_cast<std::uint64_t>(submitted.displayTime),
                submitted.layerCount);
            fresh_synthetic = request && request->owned_frame &&
                request->owned_frame->synthetic;
            if (state->fps_overlay && state->manual_control.stop_requested())
                state->fps_overlay->suspend();
            downstream_end_started = std::chrono::steady_clock::now();
            // Where this submission actually lands in the scanout interval,
            // once per frame rather than only when the lock happens to
            // evaluate. Every explanation of why a working phase stops working
            // after ten to thirty seconds has assumed the grid walks away from
            // where it was put; nothing has measured it. If the phase recorded
            // here is constant while delivery decays, the schedule is exactly
            // where it was placed and it is the compositor's acceptance that
            // changed - which rules out the whole class of drift explanations.
            if (state->steamvr_delivery &&
                state->presenter_display_period > 0) {
                if (const auto anchor =
                        state->steamvr_delivery->vsync_anchor()) {
                    const auto scanout = std::chrono::nanoseconds(
                        static_cast<std::int64_t>(
                            state->presenter_display_period));
                    auto landed =
                        (downstream_end_started - anchor->at) % scanout;
                    if (landed < std::chrono::nanoseconds::zero()) {
                        landed += scanout;
                    }
                    // What the compositor says is left in the frame it is
                    // assembling, read at the moment this submission goes out.
                    // Packed above the half-of-the-pair flag, biased by a
                    // millisecond because it can be slightly negative.
                    std::uint64_t remaining = 0;
                    if (const auto left =
                            state->steamvr_delivery->frame_time_remaining()) {
                        const auto microseconds =
                            std::chrono::duration_cast<std::chrono::microseconds>(
                                *left).count() + 1000;
                        if (microseconds > 0 && microseconds < 0xFFFFFF) {
                            remaining = static_cast<std::uint64_t>(microseconds);
                        }
                    }
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::presenter_vsync_lock,
                        905,
                        static_cast<std::uint64_t>(landed.count()),
                        static_cast<std::uint64_t>(
                            state->presenter_vsync_offset.count()),
                        (fresh_synthetic ? 2u : 1u) | (remaining << 8));
                    // Only the real frame is measured against the offset. The
                    // two halves of a pair are not interchangeable - the
                    // synthetic's call costs the runtime more, and it is the
                    // real frame's scanout that delivery is judged on - so one
                    // reference phase is held, by the half that matters.
                    if (state->presenter_vsync_offset_valid &&
                        !fresh_synthetic) {
                        auto error = landed - state->presenter_vsync_offset;
                        if (error > scanout / 2) {
                            error -= scanout;
                        } else if (error < -(scanout / 2)) {
                            error += scanout;
                        }
                        state->presenter_landed_error = error;
                    }
                    // Acquire the phase the pace is aiming at, rather than
                    // creeping towards it forever.
                    //
                    // The pace computes the same error every frame from the
                    // same reading, and is then clamped to 50 microseconds a
                    // frame - a bound sized for cancelling the drift between
                    // the nominal period and the real one, which is tens of
                    // microseconds and never ends. Acquiring the phase is a
                    // different job: up to half a scanout, once. At 50 us a
                    // frame that needs 110 frames of uninterrupted correction
                    // and never gets them, because the same budget is
                    // absorbing the drift at the same time. Measured, the step
                    // sat on its clamp for 100% of frames in every second of a
                    // capture while the phase never moved, and the grid kept
                    // whatever phase it happened to be seeded with for the
                    // whole session. Across eighteen captured sessions that
                    // seed was spread evenly across the scanout and delivery
                    // ran from 58 to 86 frames a second with nothing else
                    // different - same build, same title, same machine.
                    //
                    // Measured here rather than in the pace for two reasons.
                    // The reading is taken as the submission goes out instead
                    // of before the hold, so it is the phase that actually
                    // happened; and the half of the pair is known here, which
                    // it is not when the pace runs. Only the real frame drives
                    // this, for the same reason the offset above measures only
                    // the real frame: correcting both halves towards one
                    // target would leave them fighting over it every frame.
                    //
                    // A quarter of the error per pair, so a worst-case half
                    // scanout is consumed in about a quarter of a second, and
                    // anything under the dead band is left to the pace - that
                    // is the drift job, and it is already sized for it.
                    // Every SteamVR session, both graphics APIs.
                    //
                    // This ran D3D11-only for one build, after a D3D12 UEVR
                    // title lost delivery from 90 to 46 over a minute with
                    // mispresents going from 0.1% to 60% (the pair bias of the
                    // day, since retired, wound to its ceiling alongside). The
                    // correction was blamed, because it was firing on 60-76%
                    // of real frames with a standing error of +0.6 to +0.8 ms
                    // instead of acquiring once and falling silent.
                    //
                    // That standing error was the wrapped remnant of a whole
                    // scanout - see the reading's two clusters below. The same
                    // capture reads +11.96 ms of true error where the
                    // controller saw +0.85. It was never converging, because
                    // it was aiming at a target the arithmetic had hidden
                    // from it. With the fold removed it converges and goes
                    // quiet.
                    if (measured_pace_active(state) && !fresh_synthetic &&
                        remaining != 0) {
                        constexpr auto kAcquireDeadBand =
                            std::chrono::nanoseconds(250'000);
                        const auto left_at_submit =
                            std::chrono::microseconds(
                                static_cast<std::int64_t>(remaining) - 1000);
                        auto error = std::chrono::duration_cast<
                            std::chrono::nanoseconds>(left_at_submit) -
                            state->presenter_submit_margin;
                        // Not wrapped into one scanout. The target is absolute,
                        // so folding the reading hides the failure it exists to
                        // catch.
                        //
                        // The reading is bimodal, and the two modes are about
                        // one scanout apart. Measured on a real frame across a
                        // capture where delivery halved mid-session: 972
                        // submissions at 2.31 ms remaining delivered 87.9 a
                        // second, and 2195 at 13.11 ms delivered 60.3. The
                        // difference is whether the frame has one interval of
                        // lead or two - the same cliff the target constant was
                        // chosen from. But 11.15 ms of error, folded into plus
                        // or minus half a scanout, reads as +0.03 ms. The two
                        // states are arithmetically identical to a wrapped
                        // controller, so it reports itself converged while the
                        // headset receives half the frames, and nothing else
                        // in the layer can see the difference either.
                        //
                        // The same shape is in a D3D12 title's capture -
                        // clusters at 2-4 ms and 13-15 ms, a true error of
                        // +11.96 ms reading as +0.85 - so this is in the
                        // arithmetic, not in one application's behaviour.
                        //
                        // Descent cannot overshoot: the step is a quarter of
                        // the error, so the reading approaches the target from
                        // above and never crosses zero into the rollover the
                        // API warns about. The bound is a safety rail for an
                        // absurd reading, not part of the control law.
                        const auto acquire_step_ceiling = scanout / 2;
                        if (error > kAcquireDeadBand ||
                            error < -kAcquireDeadBand) {
                            const auto step = std::clamp(
                                error / 4,
                                -acquire_step_ceiling,
                                acquire_step_ceiling);
                            std::scoped_lock lock(state->presenter_mutex);
                            state->presenter_next_submit += step;
                            xrfg::bridge_flight_logger().event(
                                xrfg::BridgeFlightOperation::
                                    presenter_vsync_lock,
                                906,
                                static_cast<std::uint64_t>(
                                    error.count() + scanout.count()),
                                static_cast<std::uint64_t>(
                                    step.count() + scanout.count()),
                                remaining);
                        }
                    }
                }
            }
            // Where the application's queue stands as this frame is handed
            // over. A D3D12 runtime is given that queue at session creation
            // and judges the frame complete by the work queued on it up to
            // this submission, so this mark clearing is the earliest the
            // compositor can use the frame. 916: b the submission sequence
            // (0 for a repeat), c 2 synthetic, 1 real, 0 repeat.
            // The binding queue must have run past the application's release
            // of every image of its own that this frame names.
            // DCS VR Control (0008): a lazy swapchain the frame names goes
            // down as its runtime swapchain.
            LazyTranslation lazy_translation;
            const XrFrameEndInfo* const downstream = translate_lazy_swapchains(
                *state, &submitted, lazy_translation, /*presenter_thread=*/true);
            join_runtime_queue_to_application(
                state.get(),
                request ? request->app_release_value
                        : repeated_frame ? repeated_frame->app_release_value
                                         : 0);
            if (state->graphics_binding == SessionGraphicsBinding::d3d12) {
                signal_join_probe(
                    state.get(),
                    916,
                    request ? request->sequence : 0,
                    fresh_synthetic ? 2u : (request ? 1u : 0u));
            }
            end_result = with_runtime_entry(state, [&] {
                return state->fps_overlay
                    // No request is the presenter repeating what it already
                    // holds, to keep the cadence when the application produced
                    // nothing. It is a submission and not a frame, so the
                    // overlay must not count it.
                    ? state->fps_overlay->end_frame(
                          downstream, fresh_synthetic, request != nullptr)
                    : state->dispatch->end_frame(state->handle, downstream);
            });
            state->presenter_last_end_returned_at =
                std::chrono::steady_clock::now();
            // DCS Control (0078): a first synthetic went down unwritten.
            // Whether the runtime kept the call until its output was
            // written, and for how long, is judged with the next wait
            // (HandOverBlock): this thread's own state, no lock.
            if (leader_handed_unwritten && request && request->owned_frame &&
                XR_SUCCEEDED(end_result)) {
                state->leader_block_pending = true;
                state->leader_block_written =
                    synthetic_output_ready(*request->owned_frame);
                state->leader_block_call = std::chrono::duration_cast<
                    std::chrono::nanoseconds>(
                        state->presenter_last_end_returned_at -
                        downstream_end_started).count();
            }
            // The synthetic has reached the runtime, so its current copy can
            // go to the queue now rather than ahead of it. It has a display
            // period before the current frame that reads it is submitted.
            if (request && request->owned_frame) {
                for (const auto& pending :
                     request->owned_frame->pending_current_copies) {
                    if (pending.synthesizer) {
                        static_cast<void>(
                            pending.synthesizer->flush_current_copy(
                                state->d3d12_synthesis_queue
                                    ? runtime_queue(*state)
                                    : nullptr,
                                pending.fence_value));
                    }
                }
            }
            // Where in the period this submission landed, measured against the
            // scanout the runtime aimed it at. The epochs differ, so only
            // comparisons between these values mean anything - which is what
            // the phase correction below uses them for.
            const std::int64_t submitted_lead =
                static_cast<std::int64_t>(frame_state.predictedDisplayTime) -
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            {
                // Advance the schedule by exactly one period so this loop's
                // own cost does not compound into the cadence, and resync
                // rather than chase if a stall has put the schedule in the
                // past - catching up would submit a burst, which is the very
                // thing the pace exists to prevent.
                std::scoped_lock lock(state->presenter_mutex);
                const auto now = std::chrono::steady_clock::now();
                const auto period = std::chrono::nanoseconds(
                    static_cast<std::int64_t>(state->presenter_display_period));
                if (!state->presenter_schedule_valid ||
                    state->presenter_display_period <= 0) {
                    state->presenter_next_submit = now + period;
                    state->presenter_schedule_valid =
                        state->presenter_display_period > 0;
                    // Give the grid its phase here, at the instant the schedule
                    // is seeded, rather than sampling for it over the following
                    // seconds.
                    //
                    // Nothing is chosen: this is still whatever phase the
                    // schedule rests at, only taken before anything has moved
                    // it. What the sampling window it replaces cost was the
                    // three seconds it took - the correction that holds the
                    // phase is gated on the offset being valid, while the lead
                    // band that moves the schedule is not, so for that whole
                    // window the grid was pushed around with nothing holding
                    // it. Measured against the compositor with a fixed
                    // producer, it drifted within the first second into a state
                    // where every synthetic frame was discarded - 45 delivered
                    // frames a second out of 90 submitted - and stayed there
                    // for the rest of the session, because the window then
                    // adopted the median of its own drift and held the grid
                    // exactly where it had ended up. Taking the phase at the
                    // seed instead raised the same measurement to 77.
                    //
                    // Every later step advances the schedule by whole periods,
                    // so the phase set here is the phase for the session.
                    //
                    // Before placing it deliberately, note what constrains the
                    // choice. A fixed quarter period collided with the pair
                    // bias of the day (retired V377), whose ceiling was also a
                    // quarter period: at full bias the real frame sat exactly
                    // on a vsync boundary, and
                    // which compositor frame it belongs to then follows the
                    // prediction depth - synthetic 28.8% presented against real
                    // 86.9% at depth 0, and 92.3% against 36.8% at depth 1,
                    // swapping between them. Half a period avoided that and
                    // took one title to 86-90 delivered frames a second while
                    // costing another a third of its delivery. So a phase
                    // cannot be picked as a constant; it has to be computed
                    // against the pair's own spacing and the compositor's
                    // deadline.
                    if (state->steamvr_delivery &&
                        period > std::chrono::nanoseconds::zero()) {
                        if (const auto anchor =
                                state->steamvr_delivery->vsync_anchor()) {
                            auto seed_phase =
                                (state->presenter_next_submit - anchor->at) %
                                period;
                            if (seed_phase < std::chrono::nanoseconds::zero()) {
                                seed_phase += period;
                            }
                            state->presenter_vsync_offset = seed_phase;
                            state->presenter_vsync_offset_valid = true;

                        }
                    }
                } else {
                    // The two frames of a pair do not cost the runtime the
                    // same. Measured in Atomic Heart across 1479 pairs, with
                    // the submission record carrying which half of the pair
                    // it was: the synthetic's xrEndFrame took 2.12 ms against
                    // the current's 0.68, so an even deadline spacing produced
                    // an uneven arrival spacing (9.67 / 12.55 ms), and two
                    // arrivals 9.67 ms apart can share one scanout. (V163
                    // asserted the opposite from a capture anchored on the
                    // enqueue, which labels the previous pair's current as
                    // this pair's synthetic.)
                    //
                    // V172-V185 and V196-V376 answered that with an adaptive
                    // pair bias: the schedule advanced by period - bias after
                    // the synthetic and period + bias after the current, the
                    // bias climbing whenever the synthetic's call cost more
                    // than the real frame's. Both halves sum to two periods,
                    // so any bias puts one gap under a period, and the
                    // controller judged itself on the call cost - a reading
                    // upstream of xrEndFrame - never on what the compositor
                    // scanned out. On Cyberpunk 2077 (R.E.A.L. VR, SteamVR
                    // 90 Hz) the synthetic's call sat at 1.7 ms for 80 s
                    // without ever shrinking, the bias held its 2.78 ms
                    // ceiling, the pair went out 13.3 / 9.4 ms and the headset
                    // received 77 frames a second against 90.0 with the bias
                    // at zero; with the climb off the block was still there
                    // and cost nothing. Skyrim VR through OpenComposite, the
                    // one session where zeroing the bias had once made the
                    // real frame block the runtime's one-second timeout, ran
                    // at 90.0 on the same build with a worst call of 11.7 ms:
                    // that case belonged to the shallow pipeline. So the pair
                    // advances evenly, and the pace owns where each half lands.
                    //
                    // What the pair cost and how far apart it landed. Both are
                    // recorded per submission and smoothed; nothing schedules
                    // on them.
                    if (request) {
                        const auto call = now - downstream_end_started;
                        auto& mean = fresh_synthetic
                            ? state->presenter_synthetic_call_mean
                            : state->presenter_real_call_mean;
                        mean = mean.count() == 0
                            ? std::chrono::duration_cast<
                                  std::chrono::nanoseconds>(call)
                            : mean + (std::chrono::duration_cast<
                                          std::chrono::nanoseconds>(call) -
                                      mean) / 16;
                        // The arrival gap, measured where it matters: between
                        // the two hand-overs, so it already carries whatever
                        // the runtime spent inside the synthetic's call.
                        if (fresh_synthetic) {
                            state->presenter_synthetic_returned_at = now;
                            if (state->presenter_real_returned_at !=
                                std::chrono::steady_clock::time_point{}) {
                                const auto lead = std::chrono::duration_cast<
                                    std::chrono::nanoseconds>(
                                    now - state->presenter_real_returned_at);
                                if (lead > std::chrono::nanoseconds::zero() &&
                                    lead < period * 4) {
                                    auto& lead_mean =
                                        state->presenter_pair_lead_gap_mean;
                                    lead_mean = lead_mean.count() == 0
                                        ? lead
                                        : lead_mean + (lead - lead_mean) / 16;
                                }
                                state->presenter_real_returned_at = {};
                            }
                        } else if (state->presenter_synthetic_returned_at !=
                                   std::chrono::steady_clock::time_point{}) {
                            const auto gap = std::chrono::duration_cast<
                                std::chrono::nanoseconds>(
                                now - state->presenter_synthetic_returned_at);
                            if (gap > std::chrono::nanoseconds::zero() &&
                                gap < period * 4) {
                                state->presenter_pair_gap_mean =
                                    state->presenter_pair_gap_mean.count() == 0
                                        ? gap
                                        : state->presenter_pair_gap_mean +
                                              (gap -
                                               state->presenter_pair_gap_mean) /
                                                  16;
                            }
                            state->presenter_synthetic_returned_at = {};
                            state->presenter_real_returned_at = now;
                        } else {
                            state->presenter_real_returned_at = now;
                        }
                    }
                    // A long synthetic xrEndFrame is the runtime holding the
                    // call while the pixels finish; read it as load, not as a
                    // fault to correct. V172-V185 corrected it by spacing the
                    // pair unevenly and cost about a third of the frames that
                    // reached the headset while every instrument here read
                    // healthy; V196-V376 did it adaptively and cost the same
                    // third on Cyberpunk 2077. Every instrument here sits
                    // upstream of xrEndFrame and none can see what the
                    // compositor scanned out. Do not close a loop on these
                    // three again without measuring delivery alongside;
                    // steamvr_delivery records it from the compositor on
                    // SteamVR, and xrfg_steamvr_delivery_probe reads it live.
                    constexpr std::uint32_t kCallReportFrames = 15;
                    if (++state->presenter_call_report_tick >=
                        kCallReportFrames) {
                        state->presenter_call_report_tick = 0;
                        xrfg::bridge_flight_logger().event(
                            xrfg::BridgeFlightOperation::presenter_transition,
                            301,
                            static_cast<std::uint64_t>(
                                state->presenter_synthetic_call_mean.count()),
                            static_cast<std::uint64_t>(
                                state->presenter_real_call_mean.count()),
                            static_cast<std::uint64_t>(
                                state->presenter_pair_lead_gap_mean.count()));
                    }
                    // A pair and a repeat advance alike: one period.
                    state->presenter_next_submit += period;
                    // Cancel the drift between this schedule's clock and the
                    // display's.
                    //
                    // The schedule advances by a nominal period on
                    // steady_clock; the scanout runs on the headset's own
                    // oscillator. Measured against the compositor, the two
                    // differ by about twenty parts per million - the submission
                    // walked 0.22 ms up the scanout interval in fifteen seconds
                    // - and delivery is only whole while it sits inside a
                    // window roughly 0.2 ms wide. So a phase that works stops
                    // working in ten to fifteen seconds, which is what made
                    // every attempt to choose one contradict the last.
                    //
                    // Proportional and small on purpose: twenty ppm is 0.22
                    // microseconds a frame, so a thirty-second of the error
                    // holds it with about seven microseconds left over, a
                    // thirtieth of the window. Nothing here needs to move fast,
                    // and a correction that can move fast is one that can walk
                    // the grid somewhere worse.
                    if (state->presenter_vsync_offset_valid &&
                        !measured_pace_active(state)) {
                        constexpr std::int64_t kDriftGain = 32;
                        constexpr auto kDriftStepCeiling =
                            std::chrono::nanoseconds(10'000);
                        auto step = state->presenter_landed_error / kDriftGain;
                        if (step > kDriftStepCeiling) {
                            step = kDriftStepCeiling;
                        } else if (step < -kDriftStepCeiling) {
                            step = -kDriftStepCeiling;
                        }
                        state->presenter_next_submit -= step;
                    }
                    // Hold the grid against the display's own clock.
                    //
                    // Everything else in this function infers where the scanout
                    // is from how the runtime behaved. It has to, because the
                    // schedule is a steady_clock grid advancing by a nominal
                    // period against a display whose true period is not exactly
                    // that - so it drifts, continuously, and every correction
                    // here is chasing that drift after the fact.
                    //
                    // GetTimeSinceLastVsync says where the scanout actually is.
                    // The offset to hold is not chosen: the first anchor records
                    // wherever the servo had already settled, and from then on
                    // this only removes the drift away from it. That cannot put
                    // the grid anywhere the existing machinery would not have,
                    // which is the point - a wrong offset is the failure the
                    // comment on presenter_next_submit describes, where every
                    // submission misses and is latched there for the session.
                    //
                    // Bounded and gradual for the same reason, and it runs only
                    // once the rate is right: a grid that is skipping slots has
                    // no stable phase to hold.
                    //
                    // Sampled after the synthetic only, never after the real
                    // frame. The deadlines are evenly spaced but the two halves
                    // do not arrive evenly - the runtime's own call costs differ
                    // between them, and that difference falls between the two
                    // submissions. Measured on Hogwarts Legacy through UEVR:
                    // 9.5 ms from synthetic to real and 13.1 ms back, steady.
                    //
                    // Sampling both halves therefore mixes two populations
                    // about 1.8 ms apart, and taking every fourth submission
                    // aliases against a two-cycle alternation, so which
                    // population is read depends on where the count happens to
                    // land. The lock reads that as drift and corrects against
                    // it: mean error 2.77 ms with swings across the full
                    // +/- half period, against 0.018 ms on a title whose halves
                    // arrive nearly together. It was not holding a phase, it
                    // was chasing an alternation.
                    //
                    // One half is enough. The grid advances by a whole period
                    // between consecutive synthetics, so their phase is the
                    // schedule's phase, with nothing to alias against.
                    // The on-grid gate is applied to the correction inside,
                    // not to sampling. Observing the phase moves nothing, and
                    // gating it means the offset can never be learned on a
                    // title whose grid is rarely on-grid for long: measured on
                    // Hogwarts through UEVR, 54 samples in 32 seconds against
                    // the 64 needed, so the lock never settled at all.
                    if (state->steamvr_delivery && fresh_synthetic) {
                        constexpr std::uint32_t kVsyncLockFrames = 2;
                        if (++state->presenter_vsync_tick >= kVsyncLockFrames) {
                            state->presenter_vsync_tick = 0;
                            vsync_lock_correction = apply_vsync_phase_lock(
                                state,
                                period,
                                &vsync_lock_error_ns,
                                &vsync_lock_cost_us);
                        }
                    }
                    if (vsync_lock_correction != 0 ||
                        vsync_lock_error_ns != 0 || vsync_lock_cost_us != 0) {
                        pending_vsync_lock = true;
                        vsync_lock_offset_ns =
                            state->presenter_vsync_offset.count();
                    }
                    // Pull the grid back towards the best phase this
                    // presenter has managed. Everything else here corrects
                    // the grid's *rate* - a repeated scanout or a skipped
                    // one - and so only runs when the rate is wrong. Once one
                    // submission lands per scanout the rate is right at every
                    // phase, including phases that put the submission on top
                    // of the runtime's deadline, so those corrections switch
                    // off and whatever offset the last disturbance left is
                    // frozen. Captured: a hard scene walked the offset 7.7 ms
                    // later in two steps and it never came back, while the
                    // layer's own view stayed a flawless 45 in, 90 out, 100%
                    // on grid - the grid was self-consistent and simply in
                    // the wrong place.
                    //
                    // predictedDisplayTime is the runtime's own scanout time,
                    // so the interval from it back to the submission says
                    // where in the period this presenter sits. Only *where in
                    // the period* though - the lead itself is not comparable
                    // across a skipped slot. The runtime advances
                    // predictedDisplayTime by exactly one period per wait
                    // whether or not the presenter filled the slot, so missing
                    // one costs a whole period of lead while changing nothing
                    // about the phase. Measured on MSFS 2024 at a flat 45 in,
                    // 90 out with nothing missing: the controller read every
                    // skip as an 11 ms deficit, pulled the grid earlier by
                    // period/16 each frame chasing a period it cannot recover,
                    // and the walk tripped the step-over into the next skip.
                    // A 5 Hz limit cycle - submissions 10.645 ms apart against
                    // an 11.111 ms period across 3117 samples, ~4 slots a
                    // second discarded, and the pace sleep sawtoothing from
                    // 11 ms down to 2 and back, which is what the application
                    // sees as ratcheting CPU frame time.
                    //
                    // So reduce both sides modulo the period before comparing.
                    // A skipped slot then reads as no phase error at all,
                    // which is the truth.
                    //
                    // Reducing is not enough on its own, and the first attempt
                    // at it (V154) made a worse failure than the one it fixed.
                    // It took the difference the short way round the period,
                    // into (-period/2, period/2], so a loss of more than half
                    // a period came back with the wrong sign. Measured in
                    // Callisto Protocol: SteamVR's own xrEndFrame ran 3.8 to
                    // 8.0 ms on alternating frames for 80 ms, the presenter
                    // overran and recovered onto a grid point through one
                    // 19.4 ms gap, and the margin to the runtime's scanout
                    // dropped 8.3 ms in one step. The controller read that as
                    // being 2.8 ms *early*, corrected nothing, and the grid
                    // stayed 8.3 ms closer to the deadline for the remaining
                    // 26 seconds - a flawless 45 in, 90 out, 99.92% on grid,
                    // all of it landing too late to be shown.
                    //
                    // The two readings describe the same timeline and the lead
                    // cannot separate them. So do not try: take the deficit
                    // into [0, period) and always read it as being behind,
                    // because pulling earlier is the direction that gains
                    // margin and the step-over below is what stops it bunching.
                    // Two dead bands keep that from firing on noise - nothing
                    // under a millisecond, and nothing within an eighth of a
                    // period of a whole one, which is the reference sitting
                    // just under a steady phase after a decay step.
                    const std::int64_t period_ns = period.count();
                    const std::int64_t submitted_phase =
                        ((submitted_lead % period_ns) + period_ns) % period_ns;
                    // Distance from b forward to a, in [0, period).
                    const auto phase_deficit =
                        [period_ns](std::int64_t difference) -> std::int64_t {
                        return ((difference % period_ns) + period_ns) %
                            period_ns;
                    };
                    const std::int64_t kAheadBand = period_ns / 8;

                    // Whether the *rate* was right for this submission. Phase
                    // is only meaningful once it is - a grid that is skipping
                    // slots has no stable phase to correct towards - so the
                    // correction waits for a run of these.
                    const auto since_previous =
                        state->presenter_last_submitted_at ==
                            std::chrono::steady_clock::time_point{}
                        ? period
                        : (now - state->presenter_last_submitted_at);
                    const bool landed_on_grid =
                        since_previous > period - period / 10 &&
                        since_previous < period + period / 10;
                    state->presenter_on_grid_streak =
                        landed_on_grid ? state->presenter_on_grid_streak + 1 : 0;
                    state->presenter_last_submitted_at = now;

                    // The reference follows the best phase achieved, and bleeds
                    // down about a period every four seconds so a runtime that
                    // genuinely changes its timing is tracked rather than
                    // chased forever against a stale best.
                    //
                    // Only a submission that landed on the grid may raise the
                    // reference, and only by a small step. Without the grid
                    // test the controller feeds itself: pulling the deadline
                    // earlier lengthens the lead, the longer lead becomes the
                    // new best, and the next frame is pulled earlier again,
                    // creeping forward until the step-over shoves the deadline
                    // a whole period and starts over. Measured on a 90 Hz
                    // Pimax with the application flat at 45/s: the phase
                    // walked 6 ms earlier across a minute, the mean gap stayed
                    // a perfect 11.11 ms, and only 78% of submissions landed in
                    // their slot. Without the step limit the Callisto case
                    // above would latch its own 8.3 ms loss as the new best,
                    // because that loss is also readable as a small gain.
                    //
                    // This runs before the correction so that a submission
                    // which really is ahead sets the mark rather than being
                    // corrected towards a mark it has already passed.
                    const std::int64_t ahead_of_reference = phase_deficit(
                        submitted_phase - state->presenter_lead_reference);
                    if (!state->presenter_lead_valid ||
                        (landed_on_grid && ahead_of_reference > 0 &&
                         ahead_of_reference <= kAheadBand)) {
                        state->presenter_lead_reference = submitted_phase;
                        state->presenter_lead_valid = true;
                    } else {
                        constexpr std::int64_t kLeadReferenceDecay = 31'000;
                        state->presenter_lead_reference = phase_deficit(
                            state->presenter_lead_reference -
                            kLeadReferenceDecay);
                    }

                    // Eight consecutive on-grid submissions is a quarter of a
                    // second at 90 Hz. It is what separates the two captures
                    // above: Callisto ran clean for 26 s carrying its 8.3 ms
                    // loss, so the correction gets to run, while the MSFS
                    // capture was a deliberately hard scene skipping slots
                    // about twelve times a second, where it stays switched off
                    // and cannot ratchet.
                    // Stand down once the vsync lock has a settled offset.
                    // Both correct the grid's phase on the same gate, this one
                    // by up to period/16 against the lock's period/32, and they
                    // pull to different targets - this one to the best phase
                    // inferred from the runtime's own behaviour, the lock to a
                    // measured scanout. Two controllers on one variable is not
                    // a tuning problem: measured, the lock sat saturated at its
                    // clamp for sixty-eight seconds while this dragged the grid
                    // back every fourth sample, a perfect sawtooth that never
                    // converged. The lock knows the phase; this infers it.
                    if (state->presenter_on_grid_streak >=
                            kPhaseCorrectionGridStreak &&
                        !state->presenter_vsync_offset_valid) {
                        const std::int64_t deficit = phase_deficit(
                            state->presenter_lead_reference - submitted_phase);
                        constexpr std::int64_t kLeadTolerance = 1'000'000;
                        if (deficit > kLeadTolerance &&
                            deficit < period_ns - kAheadBand) {
                            const auto correction =
                                std::min<std::chrono::nanoseconds>(
                                    period / 16,
                                    std::chrono::nanoseconds(deficit));
                            state->presenter_next_submit -= correction;
                        }
                    }
                    // fresh full period for being late. Resetting to now+period
                    // instead made every cycle cost a period plus whatever the
                    // loop took, which is how a 11.11 ms pace produced 15.5 ms
                    // submissions and held the runtime to 64/s.
                    if (state->presenter_next_submit <= now) {
                        const auto behind = now - state->presenter_next_submit;
                        state->presenter_next_submit +=
                            (behind / period + 1) * period;
                    }
                    // Then step off any deadline that falls too soon after the
                    // frame just handed over. The schedule is an absolute grid
                    // and knows nothing about how long this submission took;
                    // when the runtime's own xrEndFrame ran long - 3.7 ms
                    // typical against 17 ms worst on SteamVR - the next grid
                    // point can be a couple of milliseconds away, so the pair
                    // lands inside one scanout window and the compositor keeps
                    // only the later one. That is the bunching the pace exists
                    // to prevent, reappearing after an overrun instead of at
                    // free-run: measured as a repeating on-grid, long, short
                    // cadence with 28.8% of gaps under 9 ms against an 11.11 ms
                    // period.
                    //
                    // The threshold has to clear the bunching without eating
                    // slots the presenter could still have filled. Stepping
                    // over costs a whole scanout - the slot shows a repeat -
                    // so the band is not free, and at half a period it fires
                    // on roughly half the deadlines left behind an overrun,
                    // which is exactly the case where content is already
                    // scarce. A quarter still clears the 3.7 ms typical
                    // xrEndFrame that produces the bunching, and keeps the
                    // deadlines between a quarter and a half of a period out
                    // - about 2.8 ms of every 11.11 - that half a period
                    // discarded.
                    //
                    // Steady state is unaffected either way: the deadline
                    // there already falls about 7 ms after the handover, so
                    // neither threshold fires. Chaining every deadline off
                    // the handover instead would add the loop's own cost to
                    // each cycle, which is what held an earlier build to
                    // 64/s.
                    //
                    // If this is too narrow it will show as submission gaps
                    // bunching under about 9 ms against the 11.11 ms period,
                    // which is the compositor discarding one of a pair.
                    const auto earliest = now + period / 4;
                    while (state->presenter_next_submit < earliest) {
                        state->presenter_next_submit += period;
                    }
                }
            }
            xrfg::bridge_flight_logger().end(
                end_token,
                xrfg::BridgeFlightOperation::internal_end_frame,
                end_result,
                static_cast<std::uint64_t>(submitted.displayTime),
                submitted.layerCount,
                frame_state.shouldRender);
        }
        // c carries which half of the pair this was: 2 synthetic, 1 current,
        // 0 a repeat. Without it the two are indistinguishable in a capture -
        // anchoring on the enqueue does not work, because the submission that
        // follows it is the previous pair's current, not this pair's
        // synthetic. That mislabelling is what made the V162 margin
        // comparison name the wrong frame.
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_submission,
            end_result,
            request ? request->sequence : 0,
            static_cast<std::uint64_t>(frame_state.predictedDisplayTime),
            request ? (fresh_synthetic ? 2u : 1u) : 0u);
        if (pending_vsync_lock) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_vsync_lock,
                vsync_lock_error_ns,
                static_cast<std::uint64_t>(
                    vsync_lock_correction < 0 ? -vsync_lock_correction
                                              : vsync_lock_correction),
                static_cast<std::uint64_t>(vsync_lock_offset_ns),
                static_cast<std::uint64_t>(vsync_lock_cost_us));
        }
        // Whether the compositor put the frame before this one on the vsync it
        // was predicted for. Submission counts cannot see this: a frame can be
        // accepted, correctly spaced and aimed at a distinct slot and still be
        // shown somewhere else, which is the loss every layer-side instrument
        // reads as healthy. Recorded per submission so a dip can be attributed
        // to individual frames rather than averaged across a second.
        if (state->steamvr_delivery) {
            if (const auto presented =
                    state->steamvr_delivery->last_presentation()) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_frame_presented,
                    presented->mispresented,
                    request ? request->sequence : 0,
                    // The compositor's own account, packed above the frame
                    // index: this frame's flags in bits 32-47 and the OR across
                    // the window in 48-63. The index is a 32-bit counter, so
                    // the room is there.
                    static_cast<std::uint64_t>(presented->frame_index) |
                        (static_cast<std::uint64_t>(
                             presented->reprojection_flags & 0xFFFFU)
                         << 32) |
                        (static_cast<std::uint64_t>(
                             presented->reprojection_flags_window & 0xFFFFU)
                         << 48),
                    // Skipped in bits 8-15 and presents in 0-7 as before, with
                    // what the compositor attributes to this frame's rendering
                    // above them: application GPU microseconds in 16-39 and its
                    // own in 40-63.
                    (static_cast<std::uint64_t>(
                         presented->compositor_render_gpu_us & 0xFFFFFFU)
                     << 40) |
                        (static_cast<std::uint64_t>(
                             presented->total_render_gpu_us & 0xFFFFFFU)
                         << 16) |
                        (static_cast<std::uint64_t>(presented->skipped) << 8) |
                        presented->presents);
                // Margin in whole scanouts, which is the unit the compositor
                // decides in. Diagnostic only: nothing reads these yet, and the
                // question they exist to answer is whether the count holds
                // steady while delivery is whole and changes at the edges.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_vsync_lock,
                    908,
                    presented->ready_vsyncs,
                    presented->vsyncs_to_first_view,
                    presented->presents);
                // The compositor's own timeline for the same frame: where its
                // running start and its render fell, and where our submission
                // and our wait arrived, all against the vsync it measures
                // from. The submit margin stands in for this window; recorded
                // so it can be read instead of assumed.
                // Diagnostic only.
                //
                // Each millisecond offset is packed into 16 bits, in 10 us
                // units biased by 32768 - plus or minus 327 ms, far more than
                // a frame. 910 and 911 carry the frame index in a so the two
                // halves join; 910's b is the frame's vsync reference in
                // microseconds of the compositor's clock, and 912 puts the
                // most recent vsync on this log's clock beside the
                // compositor's frame counter, so the two clocks can be tied
                // together afterwards.
                if (xrfg::bridge_flight_logger().enabled()) {
                    const auto pack = [](float ms) -> std::uint64_t {
                        const double units =
                            static_cast<double>(ms) * 100.0 + 32768.0;
                        return static_cast<std::uint64_t>(
                            std::clamp(units, 0.0, 65535.0));
                    };
                    const auto pack4 = [&](float first, float second,
                                           float third, float fourth) {
                        return pack(first) | (pack(second) << 16) |
                            (pack(third) << 32) | (pack(fourth) << 48);
                    };
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::presenter_vsync_lock,
                        910,
                        presented->frame_index,
                        static_cast<std::uint64_t>(
                            std::max(0.0, presented->system_time_seconds) *
                            1e6),
                        pack4(
                            presented->wait_get_poses_called_ms,
                            presented->new_poses_ready_ms,
                            presented->new_frame_ready_ms,
                            presented->compositor_render_start_ms));
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::presenter_vsync_lock,
                        911,
                        presented->frame_index,
                        0,
                        pack4(
                            presented->compositor_update_start_ms,
                            presented->compositor_update_end_ms,
                            presented->client_frame_interval_ms,
                            presented->compositor_idle_cpu_ms));
                    if (const auto anchor =
                            state->steamvr_delivery->vsync_anchor()) {
                        LARGE_INTEGER counter{};
                        QueryPerformanceCounter(&counter);
                        const auto steady_now = std::chrono::steady_clock::now();
                        const std::int64_t vsync_log_us =
                            xrfg::bridge_flight_logger().microseconds_for_counter(
                                counter.QuadPart) -
                            std::chrono::duration_cast<
                                std::chrono::microseconds>(
                                steady_now - anchor->at)
                                .count();
                        xrfg::bridge_flight_logger().event(
                            xrfg::BridgeFlightOperation::presenter_vsync_lock,
                            912,
                            static_cast<std::uint64_t>(
                                std::max<std::int64_t>(0, vsync_log_us)),
                            anchor->frame_counter,
                            0);
                    }
                }
                // The margin used to walk itself down from here, half a
                // millisecond at a time, whenever more than 30% of a 450-frame
                // window was presented other than once. It is gone, and the
                // premise is why: it read every loss as "past the running
                // start, give margin back", and the loss that actually occurs
                // here is pairs colliding into one compositor frame because
                // the runtime's own xrEndFrame jittered by more than the
                // margin. Narrowing the margin makes that strictly worse, so
                // the controller steered into the fault while reporting that
                // it was steering out of it, and it only ever moved one way so
                // nothing walked it back.
                //
                // Do not reinstate it without an instrument that separates the
                // two causes. Delivery alone cannot: both look like frames
                // presented more than once.
            }
        }
        // Every compositor frame that settled since the last submission,
        // including the ones it presented zero times - the direct record of a
        // frame the compositor had and never showed, which the records above
        // cannot carry because they describe the newest presented frame only.
        // 915: a frame index; b the frame's vsync reference in microseconds of
        // the compositor's clock; c the same 16-bit packing as 910 for
        // WaitGetPosesCalled | NewFrameReady<<16 | CompositorRenderStart<<32,
        // then presents (8 bits) <<48 and mispresented (8 bits) <<56.
        // Diagnostic only, logging on only.
        if (state->steamvr_delivery && xrfg::bridge_flight_logger().enabled()) {
            const auto pack = [](float ms) -> std::uint64_t {
                const double units = static_cast<double>(ms) * 100.0 + 32768.0;
                return static_cast<std::uint64_t>(
                    std::clamp(units, 0.0, 65535.0));
            };
            for (const auto& frame : state->steamvr_delivery->settled_frames()) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::presenter_vsync_lock,
                    915,
                    frame.frame_index,
                    static_cast<std::uint64_t>(
                        std::max(0.0, frame.system_time_seconds) * 1e6),
                    pack(frame.wait_get_poses_called_ms) |
                        (pack(frame.new_frame_ready_ms) << 16) |
                        (pack(frame.compositor_render_start_ms) << 32) |
                        (static_cast<std::uint64_t>(
                             std::min<std::uint32_t>(frame.presents, 255))
                         << 48) |
                        (static_cast<std::uint64_t>(
                             std::min<std::uint32_t>(frame.mispresented, 255))
                         << 56));
            }
        }
        // DCS VR Control (0006): what this submission was, and how long after
        // its slot's wait it reached the runtime, less the pace's own hold.
        using xrfg::latency::SubmissionKind;
        const SubmissionKind submission_kind = !request
            ? SubmissionKind::repeat
            : !request->owned_frame || !request->owned_frame->synthetic
                ? SubmissionKind::real
                : request->owned_frame->leads_frame &&
                        !request->owned_frame->skip_led
                    ? SubmissionKind::gen1
                    : SubmissionKind::gen2;
        // DCS Control (0032): a slot with nothing fresh in it (the previous
        // frame again) puts every frame still to go out a slot later.
        if (!request && XR_SUCCEEDED(end_result) &&
            state->cadence_running.load(std::memory_order_relaxed)) {
            state->cadence_slip.fetch_add(1);
        }
        const std::int64_t wait_to_submit = std::max<std::int64_t>(
            0,
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                downstream_end_started - wait_returned - pace_hold)
                .count());
        const bool submitted_late = slot_timed &&
            xrfg::latency::submission_late(wait_to_submit);
        xrfg::latency::LateSkipStep skip_step{};
        const bool skip_controlled = state->late_frame_skip_enabled &&
            !state->dispatch->steamvr_runtime;
        {
            std::scoped_lock lock(state->presenter_mutex);
            // DCS Control (0050): a slot re-presented from the late-frame
            // skip's copy has gone out (notified below).
            state->hold_repeat_in_flight = 0;
            // DCS Control (0059): the slot lost above (cadence_slip): every
            // frame told so far lands a slot later, as designed, and is not
            // judged by the resync.
            if (!request && XR_SUCCEEDED(end_result) &&
                state->cadence_running.load(std::memory_order_relaxed)) {
                state->cadence_resync.settle(static_cast<xrfg::latency::Nanoseconds>(
                    state->last_virtual_display_time));
            }
            if (request) {
                request->result = end_result;
                request->completed = true;
                if (state->outstanding_presenter_submissions != 0) {
                    --state->outstanding_presenter_submissions;
                }
                if (XR_SUCCEEDED(end_result) && request->owned_frame &&
                    !state->pipelined_presenter_mode) {
                    state->presenter_last_frame = request->owned_frame;
                } else if (state->pipelined_presenter_mode) {
                    // A persistent pipelined application may destroy or replace
                    // XrSpace and non-projection swapchain handles as soon as
                    // its xrEndFrame returns. Never repeat retained application
                    // handles beyond that call boundary; let the runtime hold
                    // the last submitted image until the next owned pair.
                    state->presenter_last_frame.reset();
                }
                // DCS VR Control (0006): what the late-frame skip may
                // re-present is always the last fresh submission, and only a
                // real frame made of the layer's own projection layers - so
                // it never shows anything older than what the runtime last
                // had, nor any handle of the application's.
                state->presenter_previous_real =
                    submission_kind == SubmissionKind::real &&
                    XR_SUCCEEDED(end_result);
                state->presenter_skip_repeat =
                    state->presenter_previous_real && request->owned_frame &&
                        skip_repeat_safe(*request->owned_frame)
                    ? request->owned_frame
                    : nullptr;
            } else if (depth_slot) {
                // DCS VR Control (0007): the next slot is still the first
                // synthetic's.
                state->presenter_skip_slot_consumed = false;
            } else {
                state->presenter_previous_real = false;
                state->presenter_skip_slot_consumed = skip_slot;
            }
            // The skip's evidence: one observation per first synthetic's
            // slot, 3X off SteamVR only. DCS VR Control (0009): and, under
            // the deeper pipeline, only once it has no slot left to take -
            // a slot more fixes lateness without losing a frame. A skip
            // already on is always judged, so it can let go.
            if (skip_controlled && slot_timed && gen1_slot && !depth_slot &&
                state->frames_per_application_frame > 2 &&
                (skip_slot || state->late_skip.active() ||
                 state->triple_depth.exhausted())) {
                const auto now_ns = steady_nanoseconds(downstream_end_started);
                if (skip_slot) {
                    skip_step = state->late_skip.observe_skipped(
                        now_ns, skip_would_be_ready);
                } else if (submission_kind == SubmissionKind::gen1) {
                    skip_step = state->late_skip.observe_leader(
                        now_ns, submitted_late);
                } else if (submission_kind == SubmissionKind::repeat) {
                    // The slot came with nothing queued: its first synthetic
                    // missed it entirely.
                    skip_step = state->late_skip.observe_leader(now_ns, true);
                }
                if (skip_step.transition !=
                    xrfg::latency::LateSkipTransition::none) {
                    state->late_skip_active = state->late_skip.active();
                }
            }
            // DCS VR Control (0007): and the deeper pipeline's, which takes
            // one more slot while first synthetics keep going out late.
            // DCS VR Control (0009): off SteamVR, first synthetics are
            // judged by their slack instead (drain_triple_slack): one handed
            // over on time but written long after went unseen here, and one
            // written a moment late is shown all the same.
            if (slot_timed && gen1_slot && !depth_slot &&
                state->triple_depth.active &&
                state->frames_per_application_frame > 2) {
                if (skip_slot) {
                    state->triple_depth.observe_leader(!skip_would_be_ready);
                } else if (!state->dispatch->steamvr_runtime) {
                    // Judged by drain_triple_slack.
                } else if (submission_kind == SubmissionKind::gen1) {
                    state->triple_depth.observe_leader(submitted_late);
                } else if (submission_kind == SubmissionKind::repeat) {
                    state->triple_depth.observe_leader(true);
                }
            }
            if (XR_FAILED(end_result)) {
                fail_pending_presenter_submissions_locked(*state, end_result);
            }
        }
        state->presenter_condition.notify_all();
        // Recorded and passed on outside presenter_mutex.
        if (slot_timed) {
            state->submission_tally.add(submission_kind, wait_to_submit);
            // DCS Control (0079): first synthetics handed over late in a
            // row, for the application's hold (ReleaseRephase); one on time
            // ends the run.
            if (submission_kind == SubmissionKind::gen1) {
                if (submitted_late) {
                    state->leader_late_streak.fetch_add(
                        1, std::memory_order_relaxed);
                } else {
                    state->leader_late_streak.store(
                        0, std::memory_order_relaxed);
                }
            }
            if (skip_slot) {
                ++state->skip_slots_second;
                state->skip_ready_second += skip_would_be_ready ? 1U : 0U;
            }
            // A wait past the stall bound is a pause or a loading screen, not
            // a rate (see AdaptiveConfig::stall).
            if (submitted_late && state->adaptive_active.load() &&
                wait_to_submit <= xrfg::latency::AdaptiveConfig{}.stall) {
                // DCS Control (0059): a frame of adaptive cadence's 1X (its
                // own cadence; the controller's where it carries none) only
                // past cadence_one_deadline: R110's hand-overs 2-5.6 ms late
                // were shown in their slot, and counted missed they took 1X
                // down at 6-8 ms of work.
                const std::uint32_t request_cadence =
                    request && request->owned_frame
                    ? request->owned_frame->cadence_frames
                    : 0U;
                const bool cadence_one_frame =
                    state->cadence_running.load(std::memory_order_relaxed) &&
                    (request_cadence != 0
                         ? request_cadence == 1
                         : state->cadence_hold.load(std::memory_order_relaxed) == 1);
                const bool one_within_deadline = cadence_one_frame &&
                    wait_to_submit < xrfg::latency::cadence_one_deadline(
                        static_cast<xrfg::latency::Nanoseconds>(
                            state->presenter_display_period));
                // DCS Control (0079): and the first synthetic of a frame of
                // 2 or 3 under adaptive cadence at the shallow depth, only
                // from the same deadline on
                // (xrfg::latency::cadence_leader_missed).
                // Not while 0078's detector is armed (a runtime holding
                // xrEndFrame): there every count is 0078's own.
                const bool leader_within_deadline =
                    state->cadence_accountable_enabled &&
                    !state->deep_pipeline && !cadence_one_frame &&
                    !state->leader_lead_armed.load(std::memory_order_relaxed) &&
                    state->cadence_running.load(std::memory_order_relaxed) &&
                    submission_kind == SubmissionKind::gen1 &&
                    !xrfg::latency::cadence_leader_missed(
                        wait_to_submit,
                        static_cast<xrfg::latency::Nanoseconds>(
                            state->presenter_display_period),
                        true);
                if (state->frames_per_application_frame == 2 && request &&
                    !one_within_deadline && !leader_within_deadline) {
                    // 2X: a slot that went out late is a slot missed.
                    // DCS Control (0032): adaptive cadence's 1X as well.
                    state->adaptive_missed_slots.fetch_add(1);
                    if (state->cadence_running.load(std::memory_order_relaxed) &&
                        state->cadence_hold.load(std::memory_order_relaxed) == 1) {
                        state->cadence_missed_second.fetch_add(1);
                    }
                } else if (one_within_deadline || leader_within_deadline) {
                    // DCS Control (0059): shown in its slot; not a miss.
                    // DCS Control (0079): a first synthetic as well.
                } else if (submission_kind == SubmissionKind::gen1) {
                    state->adaptive_late_leaders.fetch_add(1);
                }
            }
        }
        if (skip_step.transition != xrfg::latency::LateSkipTransition::none) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::submission_timing,
                3,
                static_cast<std::uint64_t>(skip_step.transition),
                std::min<std::uint64_t>(skip_step.window_late, 0xFFFFU) |
                    (std::min<std::uint64_t>(skip_step.window_ready, 0xFFFFU)
                     << 16),
                static_cast<std::uint64_t>(skip_step.dwell / 1'000'000));
        }
        log_submission_timing(*state, downstream_end_started, skip_controlled);
        if (XR_FAILED(end_result)) {
            break;
        }
    }

    {
        std::scoped_lock lock(state->presenter_mutex);
        if (!state->presenter_submissions.empty()) {
            const XrResult failure = XR_FAILED(state->presenter_failure)
                ? state->presenter_failure
                : XR_ERROR_SESSION_NOT_RUNNING;
            fail_pending_presenter_submissions_locked(*state, failure);
        }
    }
    state->presenter_condition.notify_all();
}

// DCS Control (0029): the application's waits for the presenter, bounded (see
// xrfg::latency::GenerationStall). Which wait ran out, for the log.
enum class PresenterWaitKind : std::uint64_t {
    capacity = 1,
    idle = 2,
    submission = 3,
    pair = 4,
    content = 5, // DCS Control (0040): presenter_content_mutex
};

// Waits on presenter_condition, presenter_mutex held through `lock`, until
// `predicate` holds or the stall bound gives up. True when it held. Sets
// `tripped` when this wait tripped the latch, for the caller to log once
// presenter_mutex is released. Takes no lock of its own: nothing here adds
// to the lock order.
template <typename Predicate>
[[nodiscard]] bool wait_presenter_bounded(
    SessionState& state,
    std::unique_lock<std::mutex>& lock,
    Predicate predicate,
    bool& tripped) {
    return xrfg::latency::wait_bounded(
        state.presenter_condition,
        lock,
        predicate,
        [&] { return state.generation_stall.wait_bound(); },
        [&] {
            const auto verdict = state.generation_stall.timed_out(
                steady_nanoseconds(std::chrono::steady_clock::now()));
            if (verdict == xrfg::latency::StallVerdict::tripped) {
                tripped = true;
                state.generation_stalled = true;
                ++state.generation_stall_serial;
            }
            return verdict == xrfg::latency::StallVerdict::keep_waiting;
        });
}

// result=950: an application wait for the presenter ran out and generation
// fails open until a scene change, a new presenter or the runtime focusing
// the session again. a= which wait (1 capacity, 2 idle, 3 a submission, 4
// the once-per-pair hold, 5 the presenter's content lock - DCS Control
// 0040), b= its bound in milliseconds, c= trips this session. Never under
// presenter_mutex.
void log_generation_stall(PresenterWaitKind kind, std::uint32_t trips) noexcept {
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition,
        950,
        static_cast<std::uint64_t>(kind),
        static_cast<std::uint64_t>(
            xrfg::latency::GenerationStall::kWaitBound / 1'000'000),
        trips);
}

// DCS Control (0040): takes presenter_content_mutex into `lock`, bounded as the
// waits for the presenter are (GenerationStall::wait_bound, the quiet period
// riding out a long one). The presenter holds it across the runtime's
// xrEndFrame, so a presenter wedged in there held the application's thread
// with it for good. False when the bound gave up: the latch has tripped
// (logged here, result=950 a= 5, once) and the caller fails open, touching
// nothing the lock guards. Neither presenter_mutex nor the content lock may
// be held by the caller (presenter_mutex is taken between tries).
[[nodiscard]] bool lock_presenter_content_bounded(
    SessionState& state, std::unique_lock<std::timed_mutex>& lock) {
    lock = std::unique_lock<std::timed_mutex>(
        state.presenter_content_mutex, std::defer_lock);
    for (;;) {
        xrfg::latency::Nanoseconds bound = 0;
        {
            std::scoped_lock presenter_lock(state.presenter_mutex);
            bound = state.generation_stall.wait_bound();
        }
        if (lock.try_lock_for(std::chrono::nanoseconds(bound))) {
            return true;
        }
        xrfg::latency::StallVerdict verdict{};
        std::uint32_t trips = 0;
        {
            std::scoped_lock presenter_lock(state.presenter_mutex);
            verdict = state.generation_stall.timed_out(
                steady_nanoseconds(std::chrono::steady_clock::now()));
            if (verdict == xrfg::latency::StallVerdict::tripped) {
                state.generation_stalled = true;
                ++state.generation_stall_serial;
            }
            trips = state.generation_stall.trips;
        }
        if (verdict == xrfg::latency::StallVerdict::keep_waiting) {
            continue;
        }
        if (verdict == xrfg::latency::StallVerdict::tripped) {
            log_generation_stall(PresenterWaitKind::content, trips);
        }
        return false;
    }
}

// Re-arms the latch: a scene change, a new presenter, the session focused
// again. presenter_mutex held. result=951 when it was tripped (a= what
// re-armed it: 1 scene change, 2 presenter, 3 focus, 4 in flight - DCS
// Control 0040, see note_stalled_pass_through), logged by the caller.
[[nodiscard]] bool rearm_generation_stall_locked(SessionState& state) noexcept {
    const bool was_stalled = state.generation_stall.stalled;
    const auto now = steady_nanoseconds(std::chrono::steady_clock::now());
    state.generation_stall.rearm(now);
    state.generation_stalled = false;
    if (was_stalled) { // DCS Control (0042)
        state.mask_pairing_cause = 951;
        state.mask_pairing_since_ns = std::max<std::int64_t>(now, 1);
    }
    return was_stalled;
}

void log_generation_stall_rearmed(std::uint64_t by) noexcept {
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition, 951, by, 0, 0);
}

// DCS Control (0040): a frame passed through the presenter while the latch is
// tripped, `waited` long in all, its bounded waits all held (`waits_held`).
// Enough such frames in a row, well within the bound, and long enough after
// the trip, re-arm the latch in flight (xrfg::latency::GenerationStall::
// passed_through; result=951 with a= 4). Takes presenter_mutex.
void note_stalled_pass_through(
    SessionState& state, std::chrono::nanoseconds waited, bool waits_held) noexcept {
    try {
        bool rearmed = false;
        {
            std::scoped_lock lock(state.presenter_mutex);
            if (state.generation_stall.passed_through(
                    steady_nanoseconds(std::chrono::steady_clock::now()),
                    static_cast<xrfg::latency::Nanoseconds>(waited.count()),
                    waits_held)) {
                rearmed = rearm_generation_stall_locked(state);
            }
        }
        if (rearmed) {
            log_generation_stall_rearmed(4);
        }
    } catch (...) {
    }
}

// DCS Control (0016): the 3X pacing state that belongs to one presenter, one
// scene and one shape - the release delay and the epoch its slack samples
// are tagged with, a leader or probe due, the late-frame skip and the fences
// of a leader handed over unwritten. Shared by the presenter's start, a scene
// change and a live 2X/3X switch, which had drifted apart. The queue depth
// (triple_depth) and the display time correction are re-armed by each
// caller, which differ there. Under presenter_mutex.
void reset_triple_state_locked(SessionState& state) noexcept {
    state.triple_release.reset();
    ++state.triple_release_epoch;
    state.triple_release_probe_due = false;
    state.triple_leader_due = false;
    state.late_skip.reset();
    state.late_skip_active = false;
    state.presenter_skip_slot_consumed = false;
    state.unwritten_leader_ready.clear();
    // DCS Control (0078): the hand-overs still waiting for their output's
    // time and the window they were going into are the old scene's. The
    // lead itself and the runtime's latch stay: the runtime is the same
    // one, and the lead follows the new scene's lateness in a window.
    state.leader_hand_overs.clear();
    state.leader_lead.count = 0;
}

[[nodiscard]] bool start_continuous_presenter(
    const std::shared_ptr<SessionState>& state,
    std::shared_ptr<GeneratedFrameEndInfo> seed_frame,
    bool preserve_virtual_timeline,
    std::optional<XrFrameState> adopted_frame_state) noexcept {
    try {
        std::unique_lock lock(state->presenter_mutex);
        if (state->presenter_active) {
            return true;
        }
        state->presenter_adopted_frame_state_valid =
            adopted_frame_state.has_value();
        if (adopted_frame_state) {
            state->presenter_adopted_frame_state = *adopted_frame_state;
            state->presenter_adopted_frame_state.next = nullptr;
        }
        state->presenter_submissions.clear();
        state->presenter_last_frame.reset();
        state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        state->hold_repeat_in_flight = 0; // DCS Control (0050)
        state->presenter_frame_state = XrFrameState{XR_TYPE_FRAME_STATE};
        if (!preserve_virtual_timeline) {
            state->last_virtual_display_time = 0;
        }
        state->presenter_failure = XR_SUCCESS;
        state->next_presenter_sequence = 1;
        state->outstanding_presenter_submissions = 0;
        if (state->pipelined_presenter_mode && seed_frame) {
            auto request = std::make_shared<PresenterSubmission>();
            request->sequence = state->next_presenter_sequence++;
            request->owned_frame = std::move(seed_frame);
            state->presenter_submissions.push_back(std::move(request));
            state->outstanding_presenter_submissions = 1;
        } else {
            state->presenter_last_frame = std::move(seed_frame);
        }
        state->presenter_frame_state_valid = false;
        // A serial from a previous presenter would either release the first
        // wait of this one straight away or never.
        state->presenter_frame_serial = 0;
        state->application_served_serial = 0;
        state->release_rephase_anchor = false; // DCS Control (0079)
        state->application_release_display_time = 0;
        state->application_release_serial = 0;
        // DCS Control (0032): a new presenter's slots start again from its
        // own prediction.
        state->cadence_told_base = 0;
        state->cadence_slip = 0;
        state->cadence_resync.reset(); // DCS Control (0059)
        // A schedule left over from a previous presenter would stall the first
        // submission of this one.
        // A display time from a previous presenter says nothing about this
        // grid, and its schedule is about to be rebuilt.
        state->presenter_last_predicted_valid = false;
        state->presenter_schedule_valid = false;
        state->presenter_display_period = 0;
        state->presenter_period_rise = {}; // DCS Control (0063)
        // DCS VR Control (0006): the late-frame skip starts over off.
        // DCS Control (0016): and the rest of the 3X state with it, as at a
        // scene change - the previous presenter's release delay, leader due
        // and unwritten leaders said nothing about this one.
        state->presenter_previous_real = false;
        reset_triple_state_locked(*state);
        // DCS VR Control (0007): a new presenter's queue has no depth yet.
        const std::uint32_t slots_before = state->triple_depth.slots;
        state->triple_depth.arm(
            state->deep_pipeline, state->frames_per_application_frame);
        // DCS VR Control (0008): and the display time correction goes back
        // to the shape without the slots the old one had taken.
        const std::size_t shallow_mode = xrfg::latency::display_time_mode(
            state->frames_per_application_frame, state->deep_pipeline, 0);
        if (slots_before > 0 &&
            state->display_time_corrector.mode != shallow_mode) {
            static_cast<void>(xrfg::latency::rebase_display_time_for_depth(
                state->display_time_corrector,
                shallow_mode,
                -static_cast<std::int32_t>(slots_before),
                0));
        }
        // DCS Control (0029): a new presenter re-arms the stall latch, with
        // its first frames in the quiet period.
        const bool stall_rearmed = rearm_generation_stall_locked(*state);
        state->presenter_stop_requested = false;
        state->presenter_active = true;
        state->presenter_thread = std::thread(continuous_presenter_main, state);
        lock.unlock();
        if (stall_rearmed) {
            log_generation_stall_rearmed(2);
        }
        return true;
    } catch (...) {
        state->presenter_active = false;
        return false;
    }
}

void stop_continuous_presenter(
    const std::shared_ptr<SessionState>& state) noexcept {
    if (!state) {
        return;
    }
    try {
        {
            std::unique_lock lock(state->presenter_mutex);
            if (!state->presenter_active) {
                return;
            }
            // Let a submission the application already handed over reach the
            // runtime instead of dropping it on the floor. The application no
            // longer waits for this queue to empty, so the last frame of a
            // session is normally still sitting in it. Bounded, because
            // teardown must not depend on the presenter being healthy.
            static_cast<void>(state->presenter_condition.wait_for(
                lock, std::chrono::milliseconds(100), [&] {
                    return state->outstanding_presenter_submissions == 0 ||
                           XR_FAILED(state->presenter_failure);
                }));
            state->presenter_stop_requested = true;
        }
        state->presenter_condition.notify_all();
        if (state->presenter_thread.joinable()) {
            state->presenter_thread.join();
        }
        {
            std::scoped_lock lock(state->presenter_mutex);
            state->presenter_active = false;
            state->presenter_frame_state_valid = false;
            state->presenter_last_frame.reset();
            state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
            state->late_skip.reset();
            state->late_skip_active = false;
        }
        state->presenter_condition.notify_all();
    } catch (...) {
    }
}

[[nodiscard]] bool continuous_presenter_active(
    const std::shared_ptr<SessionState>& state) noexcept {
    std::scoped_lock lock(state->presenter_mutex);
    return state->presenter_active && !state->presenter_stop_requested;
}

// Where the once-per-pair hold keeps the application: after the pair is handed
// over, or at admission, before its synthesis is queued. It decides what
// synthesis waits behind on the GPU, and the two APIs want opposite answers.
//
// Held after the hand-over, the application queues synthesis the moment its
// images are captured, and synthesis follows the game's frame directly on the
// GPU. Native D3D12 wants exactly that: nothing of the game's waits on it.
// Hogwarts Legacy at 8344x3268 held 87+ for 67% and 69% of the time over two
// runs held there, and 44-47% over three held at admission.
//
// A D3D11 session cannot have it. The synthetic reaches the runtime through a
// copy on the game's own immediate context that first waits for synthesis to
// finish, so every D3D11 command the game issues after it waits on the GPU
// behind the whole of synthesis - and queued at capture, that is the game's
// next frame, pushed late into the synthetic's compositor slot. Held at
// admission, synthesis is queued about a pair after the capture, when that
// frame has long finished. Cyberpunk 2077 at 3088x2592: held after the
// hand-over, the compositor skipped 152 frames a minute, almost all on
// synthetic slots; at admission, 3-16.
//
// Admission has to use this hold rather than leave the capacity bound to meter
// the application: the bound counts retirements, so it releases straight after
// a real frame and the queue settles a whole pair deep, where this hold
// follows the phase the presenter's depth rule sets and gives the one period
// the pipeline is meant to add - on Cyberpunk, synthetics out 21 ms after
// their pair rather than 32.
[[nodiscard]] bool presenter_hold_at_admission(
    const SessionState& state) noexcept {
    // Vulkan has the D3D11 coupling too: its publish copy sits on the
    // application's queue and waits there for synthesis.
    return state.deep_pipeline &&
        (state.graphics_binding == SessionGraphicsBinding::d3d11 ||
         state.graphics_binding == SessionGraphicsBinding::vulkan);
}

// Holds the application until the presenter has run a whole pair since it was
// last released. Deliberately returns nothing: it is called after the frame has
// already been handed over, so a presenter that stops or fails while this waits
// must not turn a submitted frame into an error - it just stops waiting.
//
// This is the gate that paces the application on the presenter path. The
// capacity bounds in xrEndFrame sit beside it and are normally slack, so
// anything meant to move where the application runs has to move this.
//
// It is called after the pair is handed over, except in the deeper pipeline on
// a D3D11 session, where it is called at admission, before the pair's
// synthesis is queued; see presenter_hold_at_admission.
// DCS Control (0032): `frames`, where given, is the frame's own cadence
// under adaptive cadence (1, 2 or 3 presenter frames); 0 is the multiplier,
// as before.
// DCS Control (0040): true when the hold's bound ran out (the stall latch
// tripped then, or had before), for the caller to branch on: the latch
// itself may be re-armed (the session focused) before it reads it.
// DCS Control (0050): `after_hand_over`, the frame's own submissions are
// queued already (not at admission): see presenter_starved below.
[[nodiscard]] bool wait_for_presenter_pair(
    const std::shared_ptr<SessionState>& state,
    std::uint32_t frames = 0,
    bool after_hand_over = false) noexcept {
    try {
        ApplicationBlockedScope blocked; // DCS VR Control (0004)
        // The pair rate does not follow this number: the application enqueues
        // one pair per release and the presenter spends two frames on it -
        // three with 3X - so all it sets is the phase at which the
        // application renders. The depth is not set here either - the
        // presenter enforces it where it pops a submission.
        // DCS Control (0032): under adaptive cadence it is the frame's own
        // cadence, so what it queued is what the presenter takes before the
        // next release.
        const std::uint64_t kPresenterFramesPerPair = frames != 0
            ? frames
            : state->frames_per_application_frame.load();
        const auto entered = std::chrono::steady_clock::now();
        std::unique_lock lock(state->presenter_mutex);
        // DCS Control (0078): the lead (xrfg::latency::LeaderLead), where
        // the runtime's xrEndFrame waits for a first synthetic's output: the
        // release comes that much sooner - `lead.turns` presenter frames
        // this hold does not wait for, then `lead.delay` instead of the
        // release offset. Only the hold after the hand-over, at the shallow
        // depth in 2X's shape (2X's own offset is what it is taken from),
        // off SteamVR; zero everywhere else, and the hold is as it was.
        // Taken once, here: the lead may step while this waits, and the
        // next hold has it.
        xrfg::latency::LeaderLeadRelease lead{};
        bool lead_active = false;
        if (after_hand_over && state->leader_lead_enabled &&
            !state->deep_pipeline && kPresenterFramesPerPair >= 2 &&
            state->frames_per_application_frame == 2 &&
            !state->dispatch->steamvr_runtime &&
            state->presenter_display_period > 0 &&
            state->hand_over_block.latched && state->leader_lead.lead > 0) {
            lead = xrfg::latency::leader_lead_release(
                state->leader_lead.lead,
                state->application_release_offset.count(),
                static_cast<xrfg::latency::Nanoseconds>(
                    state->presenter_display_period),
                static_cast<std::uint32_t>(kPresenterFramesPerPair));
            lead_active = true;
        }
        // DCS Control (0079): first synthetics have been handed over late
        // in a row - the count below runs from the slot of the frame's real
        // frame, and the application's next frame is queued after its first
        // synthetic's slot has opened (xrfg::latency::ReleaseRephase). This
        // hold waits for one presenter frame less, once: the count is not
        // credited with it (as 0078's turns are), so every hold after it is
        // the frame's own count again, from a slot earlier. Only under
        // adaptive cadence (a frame of 2 or 3), at the shallow depth, off
        // SteamVR, and not where 0078's detector has latched: there the
        // lead is what moves the release. The told time is not touched:
        // the frame lands in the slots it would have.
        std::uint32_t rephase_streak = 0;
        std::uint64_t rephase_turn = 0;
        const bool rephase_scope = after_hand_over &&
            state->cadence_accountable_enabled && frames >= 2 &&
            !state->deep_pipeline &&
            state->cadence_running.load(std::memory_order_relaxed) &&
            state->frames_per_application_frame == 2;
        if (rephase_scope && !lead_active && !state->hand_over_block.latched) {
            rephase_streak =
                state->leader_late_streak.load(std::memory_order_relaxed);
            if (state->release_rephase.due(
                    rephase_streak, steady_nanoseconds(entered))) {
                rephase_turn = 1;
            }
        }
        // DCS Control (0029): bounded; past the bound the application goes
        // on (see xrfg::latency::GenerationStall).
        bool stall_tripped = false;
        const bool held = wait_presenter_bounded(*state, lock, [&] {
            // A presenter with nothing queued and nothing to repeat stops
            // counting until the application gives it something - which,
            // when this is called at admission, is what it is waiting to do.
            // A pipelined application leaves it in that state after every
            // submission, and so does a swapchain teardown.
            // DCS Control (0050): after the hand-over, what the 2X hold
            // re-presents (hold_repeat_locked) counts as something to repeat,
            // so a pipelined presenter whose hold engages does not release
            // the application early. Never at admission: there the queue is
            // empty because the application has not queued its frame yet, and
            // a pipelined presenter does not re-present on an empty queue (it
            // waits for a submission), so it would stop counting. After the
            // hand-over it counts through the frame's own submissions and
            // once more as it waits, which is the pair.
            const bool presenter_starved =
                state->presenter_submissions.empty() &&
                (after_hand_over ? hold_repeat_locked(*state)
                                 : state->presenter_last_frame) == nullptr;
            // DCS Control (0078): `lead.turns` of them not waited for.
            // DCS Control (0079): nor `rephase_turn`, this once.
            return state->presenter_frame_serial + lead.turns + rephase_turn >=
                       state->application_served_serial +
                           kPresenterFramesPerPair ||
                   presenter_starved ||
                   XR_FAILED(state->presenter_failure) ||
                   state->presenter_stop_requested;
        }, stall_tripped);
        if (!held) {
            const std::uint32_t trips = state->generation_stall.trips;
            lock.unlock();
            if (stall_tripped) {
                log_generation_stall(PresenterWaitKind::pair, trips);
            }
            return true;
        }
        if (XR_FAILED(state->presenter_failure) ||
            state->presenter_stop_requested) {
            return false;
        }
        // DCS Control (0079): the re-phase is used, and the run of late
        // first synthetics starts over on the frames that feel it. It moved
        // the release only where the hold ended exactly one presenter frame
        // short of the frame's count: an application already behind its
        // count was not waiting, and nothing changed for it.
        bool rephase_moved = false;
        if (rephase_turn != 0) {
            state->release_rephase.used(steady_nanoseconds(entered));
            state->leader_late_streak.store(0, std::memory_order_relaxed);
            rephase_moved = state->presenter_frame_serial + rephase_turn ==
                state->application_served_serial + kPresenterFramesPerPair;
            if (rephase_moved) {
                state->release_rephase_anchor = true;
            }
        }
        // Diagnostic only, and the number this hold is judged by. Assigning
        // the presenter's serial rather than advancing by the pair means an
        // application that arrives late catches up in one step: the surplus
        // below is what that step discards, and while it is non-zero this
        // hold is not throttling anything - the application is gated only by
        // whatever it blocks on next, which is the frame-start synthesis
        // fence, and that one meters nothing.
        const std::uint64_t served = state->application_served_serial;
        // DCS Control (0078): counted as if the presenter frames the lead
        // did not wait for had gone by: the next hold then lasts the
        // frame's own count again from this release, and a lead that
        // steps moves one release by the difference, once.
        const std::uint64_t reached = state->presenter_frame_serial + lead.turns;
        const std::uint64_t surplus =
            reached > served + kPresenterFramesPerPair
            ? reached - served - kPresenterFramesPerPair
            : 0;
        state->application_served_serial = reached;
        if (state->presenter_frame_state_valid) {
            // DCS Control (0078): the frame lands where it would have
            // without the lead (the queue is first in, first out), which is
            // `lead.turns` periods further from this release: the anchor
            // the told time's estimate is counted from moves with it, and
            // stays this release's for as many presenter frames more.
            state->application_release_display_time = lead.turns == 0
                ? state->presenter_frame_state.predictedDisplayTime
                : add_display_duration(
                      state->presenter_frame_state.predictedDisplayTime,
                      static_cast<XrDuration>(lead.turns) *
                          state->presenter_display_period);
            // DCS Control (0079): after a re-phase the release is a period
            // further from where its frame lands (the queue is first in,
            // first out: the frames land where they did), so the estimate
            // is counted from a period later, as it was before it.
            if (rephase_scope && lead.turns == 0 &&
                state->release_rephase_anchor) {
                state->application_release_display_time = add_display_duration(
                    state->application_release_display_time,
                    state->presenter_display_period);
            }
            state->application_release_serial = state->presenter_frame_serial;
            // DCS Control (0032): and how long this hold lasts.
            state->application_release_frames =
                static_cast<std::uint32_t>(kPresenterFramesPerPair) + lead.turns;
        }
        // Keep the application's completion off the pop boundary; see
        // application_completion_phase. The step is decided here, under the
        // lock, and slept after it.
        std::chrono::nanoseconds release_offset{0};
        std::int64_t steer_phase_us = -1;
        std::int64_t steer_step_us = 0;
        if (kPresenterFramesPerPair == 1) {
            // DCS Control (0032): adaptive cadence's 1X. The application
            // has one period for its frame; any delay is taken from it.
        } else if (state->frames_per_application_frame > 2) {
            // 3X is steered on synthesis readiness instead, on every
            // runtime: see triple_release.
            release_offset =
                std::chrono::nanoseconds(state->triple_release.delay);
        } else if (!state->dispatch->steamvr_runtime &&
            state->presenter_display_period > 0) {
            const auto period = std::chrono::nanoseconds(
                static_cast<std::int64_t>(state->presenter_display_period));
            auto& ring = state->application_completion_phase;
            // DCS Control (0078): not while the lead is in force. The
            // application then completes with the real frame before its own
            // still queued, so where that falls against the pop is no
            // longer what decides its frame's slot, and a step here would
            // move the very lateness the lead is steering on.
            if (!lead_active &&
                state->application_completion_samples >= ring.size()) {
                auto sorted = ring;
                std::sort(sorted.begin(), sorted.end());
                const auto median = sorted[sorted.size() / 2];
                // Only a phase the samples agree on is worth stepping to. An
                // application that cannot make half rate completes anywhere
                // in the cycle, and a step taken from such a median is noise
                // that the next eight samples undo: 97 steps in 23 s at
                // 144 Hz with the game at 55 fps. The spread is taken around
                // the median, because a phase on the boundary straddles zero
                // and the period.
                auto spread = std::chrono::nanoseconds::zero();
                for (const auto sample : sorted) {
                    auto offset = sample - median;
                    if (offset > period / 2) {
                        offset -= period;
                    } else if (offset < -(period / 2)) {
                        offset += period;
                    }
                    if (offset < std::chrono::nanoseconds::zero()) {
                        offset = -offset;
                    }
                    spread = std::max(spread, offset);
                }
                constexpr auto kCompletionPhaseBand =
                    std::chrono::nanoseconds(2'500'000);
                if (spread < period / 4 &&
                    (median < kCompletionPhaseBand ||
                     median > period - kCompletionPhaseBand)) {
                    auto step = period / 4 - median;
                    while (step < std::chrono::nanoseconds::zero()) {
                        step += period;
                    }
                    state->application_release_offset =
                        (state->application_release_offset + step) % period;
                    // Judge the next step on frames that felt this one.
                    state->application_completion_samples = 0;
                    steer_phase_us = median.count() / 1000;
                    steer_step_us = step.count() / 1000;
                }
            }
            release_offset = state->application_release_offset;
            // DCS Control (0078): what is left of it under the lead.
            if (lead_active) {
                release_offset = std::chrono::nanoseconds(lead.delay);
            }
        }
        // Never record under presenter_mutex: the presenter thread takes it
        // every frame, and this path has deadlocked the layer twice.
        lock.unlock();
        if (release_offset > std::chrono::nanoseconds::zero()) {
            // The same high-resolution timer the presenter's pace uses, for
            // the same reason: a condition variable would round the delay up
            // to the 15.6 ms system tick.
            if (state->application_release_timer == nullptr) {
                state->application_release_timer = CreateWaitableTimerExW(
                    nullptr,
                    nullptr,
                    CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                    TIMER_ALL_ACCESS);
                if (state->application_release_timer == nullptr) {
                    state->application_release_timer = CreateWaitableTimerExW(
                        nullptr, nullptr, 0, TIMER_ALL_ACCESS);
                }
            }
            if (state->application_release_timer != nullptr) {
                LARGE_INTEGER due{};
                due.QuadPart = -(release_offset.count() / 100);
                if (SetWaitableTimer(
                        state->application_release_timer,
                        &due, 0, nullptr, nullptr, FALSE)) {
                    static_cast<void>(WaitForSingleObject(
                        state->application_release_timer, INFINITE));
                }
            }
        }
        // DCS VR Control: the application starts its next frame now; its work
        // for adaptive 2X/3X is counted from here.
        state->application_released_at = std::chrono::steady_clock::now();
        // result=800: the release offset stepped. a the median completion
        // phase that triggered it, b the offset now in force, c the step,
        // all in microseconds.
        if (steer_step_us > 0) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                800,
                static_cast<std::uint64_t>(steer_phase_us),
                static_cast<std::uint64_t>(release_offset.count() / 1000),
                static_cast<std::uint64_t>(steer_step_us));
        }
        // DCS Control (0079): result=802: this hold waited one presenter
        // frame less (ReleaseRephase). a the first synthetics handed over
        // late in a row before it, b the frame's cadence, c the release
        // offset in force, in microseconds. result=803: it was not waiting
        // for one any more, and nothing moved.
        if (rephase_turn != 0) {
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::presenter_transition,
                rephase_moved ? 802 : 803,
                rephase_streak,
                kPresenterFramesPerPair,
                static_cast<std::uint64_t>(release_offset.count() / 1000));
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_pair_release,
            static_cast<std::int64_t>(surplus),
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - entered)
                    .count()),
            reached,
            served);
    } catch (...) {
    }
    return false;
}

// DCS Control (0029): bounded. Past the bound it returns XR_SUCCESS with
// the stall latch tripped (generation_stalled): the frame goes on, and the
// caller passes it through instead of generating.
// DCS Control (0040): XR_TIMEOUT_EXPIRED (a success code) past the bound, for
// the caller to branch on: a re-arm (the session focused) between the
// timeout and the caller's read of generation_stalled cleared the latch, and
// the frame went on without the room it waited for.
[[nodiscard]] XrResult wait_for_presenter_capacity(
    const std::shared_ptr<SessionState>& state,
    std::size_t maximum_outstanding) noexcept {
    try {
        ApplicationBlockedScope blocked; // DCS VR Control (0004)
        std::unique_lock lock(state->presenter_mutex);
        bool stall_tripped = false;
        const bool room = wait_presenter_bounded(*state, lock, [&] {
            return state->outstanding_presenter_submissions <=
                       maximum_outstanding ||
                   XR_FAILED(state->presenter_failure) ||
                   state->presenter_stop_requested;
        }, stall_tripped);
        if (!room) {
            const std::uint32_t trips = state->generation_stall.trips;
            lock.unlock();
            if (stall_tripped) {
                log_generation_stall(PresenterWaitKind::capacity, trips);
            }
            return XR_TIMEOUT_EXPIRED; // DCS Control (0040)
        }
        if (XR_FAILED(state->presenter_failure)) {
            return state->presenter_failure;
        }
        return state->presenter_stop_requested
            ? XR_ERROR_SESSION_NOT_RUNNING
            : XR_SUCCESS;
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

// DCS Control (0050): numbers the application frame whose capture into the
// private current images is about to begin (SessionState::capture_epoch;
// GeneratedFrameEndInfo::capture_epoch of its real frame), under `[ofxr]
// pipelined_deep_hold`. The runtime binds whichever image of a swapchain was
// released last when xrEndFrame runs, so a slot the 2X hold re-presents from
// the late-frame skip's copy must go out before a later capture takes the
// private swapchain that copy names (every kCurrentSlotCount-th frame): if
// the presenter has such a slot in the runtime's xrEndFrame now, this waits
// for it, bounded at 50 ms (slow_step result=6). The presenter checks the
// count under the same lock before it chooses the copy (hold_repeat_locked),
// so a capture that began first is never re-presented over. presenter_mutex
// only, as wait_for_presenter_capacity just before it; the presenter takes
// no lock the application holds here.
// DCS Control (0063): a wait that ran out sets `*pass_through` and returns 0
// without taking an epoch: the caller passes the frame through instead of
// capturing into the slot the presenter is re-presenting
// (xrfg::latency::capture_epoch_step). slow_step result=6 c=2 then (c=1, a
// capture after the bound ran out, no longer happens).
[[nodiscard]] std::uint64_t begin_capture_epoch(
    const std::shared_ptr<SessionState>& state,
    bool* pass_through) noexcept {
    try {
        std::unique_lock lock(state->presenter_mutex);
        const std::uint64_t next = state->capture_epoch + 1;
        const auto blocked_by_repeat = [&] {
            return state->hold_repeat_in_flight != 0 &&
                xrfg::latency::capture_slot_reused(
                    state->hold_repeat_in_flight, next, kCurrentSlotCount) &&
                !XR_FAILED(state->presenter_failure) &&
                !state->presenter_stop_requested;
        };
        bool waited = false;
        bool ran_out = false;
        const auto started = std::chrono::steady_clock::now();
        if (blocked_by_repeat()) {
            waited = true;
            ApplicationBlockedScope blocked; // DCS VR Control (0004)
            ran_out = !state->presenter_condition.wait_for(
                lock, std::chrono::milliseconds(50),
                [&] { return !blocked_by_repeat(); });
        }
        // DCS Control (0063): no capture into the re-presented slot.
        const auto step = xrfg::latency::capture_epoch_step(state->capture_epoch, ran_out);
        state->capture_epoch = step.epoch;
        lock.unlock();
        if (waited) {
            const auto took = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count();
            xrfg::bridge_flight_logger().timed_event(
                xrfg::BridgeFlightOperation::slow_step,
                6,
                static_cast<std::uint64_t>(std::max<std::int64_t>(took, 0)),
                static_cast<std::uint64_t>(std::max<std::int64_t>(took, 0) / 1000),
                handle_value(state->handle),
                step.capture ? 0U : 2U);
        }
        if (!step.capture) {
            if (pass_through != nullptr) {
                *pass_through = true;
            }
            return 0;
        }
        return next;
    } catch (...) {
        return 0;
    }
}

// DCS Control (0029): with `fail_open`, bounded: past the bound it returns
// XR_TIMEOUT_EXPIRED (a success code: nothing failed) with the stall latch
// tripped, and the caller must not take the content lock or touch anything
// the queue names. Without, as before: the swapchain and space teardown
// (PresenterResourceLifetimeGuard) and a presenter's start must not go on
// while a submission still names what they are about to change.
[[nodiscard]] XrResult wait_for_presenter_idle(
    const std::shared_ptr<SessionState>& state,
    bool fail_open) noexcept {
    try {
        ApplicationBlockedScope blocked; // DCS VR Control (0004)
        std::unique_lock lock(state->presenter_mutex);
        const auto idle = [&] {
            return state->outstanding_presenter_submissions == 0 ||
                   XR_FAILED(state->presenter_failure) ||
                   state->presenter_stop_requested;
        };
        if (!fail_open) {
            state->presenter_condition.wait(lock, idle);
        } else {
            bool stall_tripped = false;
            if (!wait_presenter_bounded(*state, lock, idle, stall_tripped)) {
                const std::uint32_t trips = state->generation_stall.trips;
                lock.unlock();
                if (stall_tripped) {
                    log_generation_stall(PresenterWaitKind::idle, trips);
                }
                return XR_TIMEOUT_EXPIRED;
            }
        }
        if (XR_FAILED(state->presenter_failure)) {
            return state->presenter_failure;
        }
        return state->presenter_stop_requested
            ? XR_ERROR_SESSION_NOT_RUNNING
            : XR_SUCCESS;
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

PresenterResourceLifetimeGuard::PresenterResourceLifetimeGuard(
    const std::shared_ptr<SessionState>& state)
    : frame_lock(state->frame_call_mutex) {
    if (continuous_presenter_active(state)) {
        // DCS Control (0050): timed (slow_step result=4, from 1 ms).
        const auto drain_started = std::chrono::steady_clock::now();
        // The content lock must be acquired AFTER the drain: the presenter
        // needs it to complete the very submissions we are waiting for.
        static_cast<void>(wait_for_presenter_idle(state, false));
        // DCS Control (0040): bounded first, so a presenter wedged in the
        // runtime trips the latch and is logged (result=950 a= 5); then on
        // without a bound, as before: the caller is about to destroy what
        // the presenter may still be using, so failing open is not an
        // option here.
        if (!lock_presenter_content_bounded(*state, content_lock)) {
            content_lock.lock();
        }
        {
            // DCS Control (0050): this also drops what the 2X hold
            // re-presents under `[ofxr] pipelined_deep_hold` (the skip's
            // copy): a hold still pending was let go by the drain above (the
            // held synthetic is a submission it waited for), and none can
            // start again before the content lock is released.
            std::scoped_lock lock(state->presenter_mutex);
            state->presenter_last_frame.reset();
            state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        }
        log_slow_step(4, drain_started, handle_value(state->handle), 0, 1); // 0050
    }
}

[[nodiscard]] std::shared_ptr<PresenterSubmission>
enqueue_presenter_submission(
    const std::shared_ptr<SessionState>& state,
    std::shared_ptr<GeneratedFrameEndInfo> owned_frame,
    const XrFrameEndInfo* borrowed_frame) {
    auto request = std::make_shared<PresenterSubmission>();
    {
        std::scoped_lock lock(state->presenter_mutex);
        if (!state->presenter_active || state->presenter_stop_requested ||
            XR_FAILED(state->presenter_failure)) {
            request->result = XR_FAILED(state->presenter_failure)
                ? state->presenter_failure
                : XR_ERROR_SESSION_NOT_RUNNING;
            request->completed = true;
            return request;
        }
        request->sequence = state->next_presenter_sequence++;
        request->owned_frame = std::move(owned_frame);
        request->borrowed_frame = borrowed_frame;
        request->queued_at = std::chrono::steady_clock::now();
        request->app_release_value = state->app_end_frame_release_value;
        // DCS Control (0048)
        request->frame_record =
            state->frame_record_end.load(std::memory_order_relaxed);
        if (request->owned_frame) {
            request->owned_frame->app_release_value =
                request->app_release_value;
        }
        state->presenter_submissions.push_back(request);
        ++state->outstanding_presenter_submissions;
        // DCS Control (0059): a presenter waiting for a 1X deadline.
        if (state->presenter_frame_event != nullptr) {
            SetEvent(state->presenter_frame_event);
        }
    }
    state->presenter_condition.notify_all();
    return request;
}

// DCS Control (0029): bounded. Past the bound the application goes on
// with XR_SUCCESS and the stall latch tripped: an owned frame stays queued
// (it names nothing of the application's), and a borrowed one - the
// application's own end info, which must not outlive this call - is taken
// back out of the queue if the presenter has not reached it yet. One the
// presenter has already taken is being handed to the runtime and is waited
// for as before: returning would leave the runtime reading freed memory.
// `ran_out`, where given, is set when the bound ran out and the borrowed
// frame was taken back out of the queue (DCS Control 0040: not when the
// presenter had it and it completed).
[[nodiscard]] XrResult wait_for_presenter_submission(
    const std::shared_ptr<SessionState>& state,
    const std::shared_ptr<PresenterSubmission>& request,
    bool* ran_out) noexcept {
    try {
        ApplicationBlockedScope blocked; // DCS VR Control (0004)
        std::unique_lock lock(state->presenter_mutex);
        const auto done = [&] {
            return request->completed || XR_FAILED(state->presenter_failure) ||
                   state->presenter_stop_requested;
        };
        bool stall_tripped = false;
        if (!wait_presenter_bounded(*state, lock, done, stall_tripped)) {
            bool released = request->owned_frame != nullptr;
            bool erased = false; // DCS Control (0040)
            if (!released) {
                auto& queue = state->presenter_submissions;
                const auto queued = std::find(queue.begin(), queue.end(), request);
                if (queued != queue.end()) {
                    queue.erase(queued);
                    erased = true;
                    if (state->outstanding_presenter_submissions != 0) {
                        --state->outstanding_presenter_submissions;
                    }
                    request->result = XR_SUCCESS;
                    request->completed = true;
                    released = true;
                }
            }
            if (!released) {
                state->presenter_condition.wait(lock, done);
            }
            // DCS Control (0040): only where the borrowed frame was taken
            // back out (never shown): one the presenter had taken and
            // completed was handed to the runtime.
            if (ran_out != nullptr && erased) {
                *ran_out = true;
            }
            const std::uint32_t trips = state->generation_stall.trips;
            const XrResult result = released
                ? XR_SUCCESS
                : request->completed
                    ? request->result
                    : XR_FAILED(state->presenter_failure)
                        ? state->presenter_failure
                        : XR_ERROR_SESSION_NOT_RUNNING;
            lock.unlock();
            state->presenter_condition.notify_all();
            if (stall_tripped) {
                log_generation_stall(PresenterWaitKind::submission, trips);
            }
            return result;
        }
        return request->completed
            ? request->result
            : XR_FAILED(state->presenter_failure)
                ? state->presenter_failure
                : XR_ERROR_SESSION_NOT_RUNNING;
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

// One application frame's submissions, in the order they are shown: the
// synthetic, the second synthetic where the session makes one (null
// otherwise), then the real frame.
[[nodiscard]] XrResult enqueue_presenter_pair(
    const std::shared_ptr<SessionState>& state,
    std::shared_ptr<GeneratedFrameEndInfo> synthetic,
    std::shared_ptr<GeneratedFrameEndInfo> extra_synthetic,
    std::shared_ptr<GeneratedFrameEndInfo> current) noexcept {
    try {
        std::scoped_lock lock(state->presenter_mutex);
        if (!state->presenter_active || state->presenter_stop_requested ||
            XR_FAILED(state->presenter_failure)) {
            return XR_FAILED(state->presenter_failure)
                ? state->presenter_failure
                : XR_ERROR_SESSION_NOT_RUNNING;
        }
        const auto queued_at = std::chrono::steady_clock::now();
        const std::uint64_t app_release_value =
            state->app_end_frame_release_value;
        auto first = std::make_shared<PresenterSubmission>();
        first->sequence = state->next_presenter_sequence++;
        first->owned_frame = std::move(synthetic);
        first->queued_at = queued_at;
        first->app_release_value = app_release_value;
        if (first->owned_frame) {
            first->owned_frame->app_release_value = app_release_value;
        }
        state->presenter_submissions.push_back(std::move(first));
        ++state->outstanding_presenter_submissions;
        if (extra_synthetic) {
            auto middle = std::make_shared<PresenterSubmission>();
            middle->sequence = state->next_presenter_sequence++;
            middle->owned_frame = std::move(extra_synthetic);
            middle->queued_at = queued_at;
            middle->app_release_value = app_release_value;
            middle->owned_frame->app_release_value = app_release_value;
            state->presenter_submissions.push_back(std::move(middle));
            ++state->outstanding_presenter_submissions;
        }
        auto second = std::make_shared<PresenterSubmission>();
        second->sequence = state->next_presenter_sequence++;
        second->owned_frame = std::move(current);
        second->queued_at = queued_at;
        second->app_release_value = app_release_value;
        // DCS Control (0048): the real frame's, for its frame_slot record.
        second->frame_record =
            state->frame_record_end.load(std::memory_order_relaxed);
        if (second->owned_frame) {
            second->owned_frame->app_release_value = app_release_value;
        }
        state->presenter_submissions.push_back(std::move(second));
        ++state->outstanding_presenter_submissions;
        // DCS Control (0059): a presenter waiting for a 1X deadline.
        if (state->presenter_frame_event != nullptr) {
            SetEvent(state->presenter_frame_event);
        }
        state->presenter_condition.notify_all();
        return XR_SUCCESS;
    } catch (...) {
        return XR_ERROR_OUT_OF_MEMORY;
    }
}

[[nodiscard]] bool capture_projection_snapshot(
    const XrFrameEndInfo* source,
    ProjectionSnapshot* output) {
    if (source == nullptr || output == nullptr || source->layerCount == 0 ||
        source->layers == nullptr) {
        return false;
    }

    ProjectionSnapshot snapshot{};
    snapshot.display_time = source->displayTime;
    snapshot.environment_blend_mode = source->environmentBlendMode;
    for (std::uint32_t layer_index = 0; layer_index < source->layerCount; ++layer_index) {
        const XrCompositionLayerBaseHeader* layer = source->layers[layer_index];
        if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            continue;
        }
        const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        if (projection->viewCount == 0 || projection->views == nullptr ||
            projection->space == XR_NULL_HANDLE) {
            return false;
        }

        ProjectionLayerSnapshot stored{};
        stored.layer_index = layer_index;
        stored.layer_flags = projection->layerFlags;
        stored.space = projection->space;
        stored.views.assign(
            projection->views,
            projection->views + projection->viewCount);
        for (std::uint32_t view_index = 0; view_index < projection->viewCount; ++view_index) {
            const XrSwapchain application_swapchain =
                projection->views[view_index].subImage.swapchain;
            if (application_swapchain == XR_NULL_HANDLE) {
                return false;
            }
            stored.views[view_index].next = nullptr;
        }
        snapshot.layers.push_back(std::move(stored));
    }
    if (snapshot.layers.empty()) {
        return false;
    }
    *output = std::move(snapshot);
    return true;
}

[[nodiscard]] bool matching_sub_image(
    const XrSwapchainSubImage& left,
    const XrSwapchainSubImage& right) noexcept {
    return left.swapchain == right.swapchain &&
           left.imageArrayIndex == right.imageArrayIndex &&
           left.imageRect.offset.x == right.imageRect.offset.x &&
           left.imageRect.offset.y == right.imageRect.offset.y &&
           left.imageRect.extent.width == right.imageRect.extent.width &&
           left.imageRect.extent.height == right.imageRect.extent.height;
}

[[nodiscard]] bool overlapping_sub_images(
    const XrSwapchainSubImage& left,
    const XrSwapchainSubImage& right) noexcept {
    if (left.imageArrayIndex != right.imageArrayIndex) {
        return false;
    }
    const std::int64_t left_right =
        static_cast<std::int64_t>(left.imageRect.offset.x) +
        left.imageRect.extent.width;
    const std::int64_t left_bottom =
        static_cast<std::int64_t>(left.imageRect.offset.y) +
        left.imageRect.extent.height;
    const std::int64_t right_right =
        static_cast<std::int64_t>(right.imageRect.offset.x) +
        right.imageRect.extent.width;
    const std::int64_t right_bottom =
        static_cast<std::int64_t>(right.imageRect.offset.y) +
        right.imageRect.extent.height;
    return left.imageRect.offset.x < right_right &&
           right.imageRect.offset.x < left_right &&
           left.imageRect.offset.y < right_bottom &&
           right.imageRect.offset.y < left_bottom;
}

[[nodiscard]] ProjectionMappingResult
build_projection_resource_mappings(const ProjectionSnapshot& snapshot) noexcept {
    ProjectionMappingResult output{};
    try {
        if (snapshot.layers.empty() || snapshot.layers.front().views.empty()) {
            output.reason = ProjectionMappingReason::no_projection_views;
            return output;
        }
        for (std::size_t projection_index = 0;
             projection_index < snapshot.layers.size();
             ++projection_index) {
            const ProjectionLayerSnapshot& layer =
                snapshot.layers[projection_index];
            for (std::size_t view_index = 0;
                 view_index < layer.views.size();
                 ++view_index) {
                const XrSwapchainSubImage& sub_image =
                    layer.views[view_index].subImage;
                const auto swapchain = find_swapchain(sub_image.swapchain);
                if (!swapchain) {
                    output.reason = ProjectionMappingReason::unknown_swapchain;
                    output.detail = handle_value(sub_image.swapchain);
                    return output;
                }
                const XrSwapchainCreateInfo& create_info =
                    swapchain->create_info;
                if (create_info.arraySize == 0 || create_info.arraySize > 2) {
                    output.reason = ProjectionMappingReason::unsupported_array_size;
                    output.detail = handle_value(sub_image.swapchain);
                    return output;
                }
                if (create_info.width == 0 || create_info.height == 0) {
                    output.reason = ProjectionMappingReason::zero_resource_extent;
                    output.detail = handle_value(sub_image.swapchain);
                    return output;
                }
                if (sub_image.imageArrayIndex >= create_info.arraySize) {
                    output.reason = ProjectionMappingReason::array_slice_out_of_range;
                    output.detail =
                        (handle_value(sub_image.swapchain) << 8) |
                        sub_image.imageArrayIndex;
                    return output;
                }
                if (sub_image.imageRect.offset.x < 0 ||
                    sub_image.imageRect.offset.y < 0) {
                    output.reason = ProjectionMappingReason::negative_subimage_offset;
                    output.detail =
                        (static_cast<std::uint64_t>(
                             static_cast<std::uint32_t>(
                                 sub_image.imageRect.offset.x)) << 32) |
                        static_cast<std::uint32_t>(sub_image.imageRect.offset.y);
                    return output;
                }
                if (sub_image.imageRect.extent.width <= 0 ||
                    sub_image.imageRect.extent.height <= 0) {
                    output.reason =
                        ProjectionMappingReason::nonpositive_subimage_extent;
                    output.detail = handle_value(sub_image.swapchain);
                    return output;
                }
                const std::uint64_t subimage_right =
                    static_cast<std::uint64_t>(sub_image.imageRect.offset.x) +
                    static_cast<std::uint32_t>(
                        sub_image.imageRect.extent.width);
                const std::uint64_t subimage_bottom =
                    static_cast<std::uint64_t>(sub_image.imageRect.offset.y) +
                    static_cast<std::uint32_t>(
                        sub_image.imageRect.extent.height);
                if (subimage_right > create_info.width ||
                    subimage_bottom > create_info.height) {
                    output.reason = ProjectionMappingReason::subimage_out_of_bounds;
                    output.detail =
                        (static_cast<std::uint64_t>(
                             static_cast<std::uint32_t>(
                                 sub_image.imageRect.extent.width)) << 32) |
                        static_cast<std::uint32_t>(
                            sub_image.imageRect.extent.height);
                    return output;
                }

                auto mapping = std::find_if(
                    output.mappings.begin(),
                    output.mappings.end(),
                    [&](const ProjectionResourceMapping& candidate) {
                        return candidate.application_swapchain ==
                               sub_image.swapchain;
                    });
                if (mapping == output.mappings.end()) {
                    ProjectionResourceMapping created{};
                    created.application_swapchain = sub_image.swapchain;
                    output.mappings.push_back(std::move(created));
                    mapping = std::prev(output.mappings.end());
                }
                const auto existing_view = std::find_if(
                    mapping->views.begin(),
                    mapping->views.end(),
                    [&](const ProjectionViewReference& reference) {
                        return matching_sub_image(
                            snapshot.layers[reference.projection_index]
                                .views[reference.view_index]
                                .subImage,
                            sub_image);
                    });
                if (existing_view == mapping->views.end()) {
                    mapping->views.push_back({projection_index, view_index});
                }
            }
        }
        for (const ProjectionResourceMapping& mapping : output.mappings) {
            const auto swapchain = find_swapchain(mapping.application_swapchain);
            if (!swapchain || mapping.views.empty() || mapping.views.size() > 2) {
                output.reason = ProjectionMappingReason::unsupported_view_layout;
                output.detail = handle_value(mapping.application_swapchain);
                return output;
            }
            std::array<bool, 2> covered_slices{};
            for (std::size_t view_index = 0;
                 view_index < mapping.views.size();
                 ++view_index) {
                const ProjectionViewReference& reference = mapping.views[view_index];
                const XrSwapchainSubImage& sub_image =
                    snapshot.layers[reference.projection_index]
                        .views[reference.view_index]
                        .subImage;
                covered_slices[sub_image.imageArrayIndex] = true;
                for (std::size_t preceding = 0;
                     preceding < view_index;
                     ++preceding) {
                    const ProjectionViewReference& preceding_reference =
                        mapping.views[preceding];
                    const XrSwapchainSubImage& preceding_sub_image =
                        snapshot.layers[preceding_reference.projection_index]
                            .views[preceding_reference.view_index]
                            .subImage;
                    if (overlapping_sub_images(sub_image, preceding_sub_image)) {
                        output.reason =
                            ProjectionMappingReason::unsupported_view_layout;
                        output.detail = handle_value(mapping.application_swapchain);
                        return output;
                    }
                }
            }
            for (std::uint32_t slice = 0;
                 slice < swapchain->create_info.arraySize;
                 ++slice) {
                if (!covered_slices[slice]) {
                    output.reason = ProjectionMappingReason::missing_array_slice;
                    output.detail = handle_value(mapping.application_swapchain);
                    return output;
                }
            }
        }
        output.reason = ProjectionMappingReason::ready;
        return output;
    } catch (...) {
        output.mappings.clear();
        output.reason = ProjectionMappingReason::exception;
        return output;
    }
}

[[nodiscard]] bool matching_projection_camera(
    const XrPosef& left_pose,
    const XrFovf& left_fov,
    const XrPosef& right_pose,
    const XrFovf& right_fov) noexcept {
    return left_pose.orientation.x == right_pose.orientation.x &&
           left_pose.orientation.y == right_pose.orientation.y &&
           left_pose.orientation.z == right_pose.orientation.z &&
           left_pose.orientation.w == right_pose.orientation.w &&
           left_pose.position.x == right_pose.position.x &&
           left_pose.position.y == right_pose.position.y &&
           left_pose.position.z == right_pose.position.z &&
           left_fov.angleLeft == right_fov.angleLeft &&
           left_fov.angleRight == right_fov.angleRight &&
           left_fov.angleUp == right_fov.angleUp &&
           left_fov.angleDown == right_fov.angleDown;
}

[[nodiscard]] std::optional<std::vector<xrfg::D3D12ReprojectionView>>
build_reprojection_views(
    const ProjectionSnapshot& snapshot,
    const ProjectionResourceMapping& mapping) {
    if (snapshot.layers.empty() || mapping.views.empty()) {
        return std::nullopt;
    }
    // The application-submitted projection pose/FOV is the authoritative
    // render-camera contract for these pixels. An application may legitimately
    // transform or replace its xrLocateViews result before submission, so the
    // raw locate sample is neither intercepted nor an eligibility condition.
    for (const ProjectionLayerSnapshot& layer : snapshot.layers) {
        for (const XrCompositionLayerProjectionView& view : layer.views) {
            if (view.subImage.swapchain != mapping.application_swapchain) {
                continue;
            }
            const auto reference = std::find_if(
                mapping.views.begin(),
                mapping.views.end(),
                [&](const ProjectionViewReference& candidate) {
                    if (candidate.projection_index >= snapshot.layers.size() ||
                        candidate.view_index >=
                            snapshot.layers[candidate.projection_index].views.size()) {
                        return false;
                    }
                    return matching_sub_image(
                        view.subImage,
                        snapshot.layers[candidate.projection_index]
                            .views[candidate.view_index]
                            .subImage);
                });
            if (reference == mapping.views.end()) {
                return std::nullopt;
            }
            if (reference->projection_index >= snapshot.layers.size() ||
                reference->view_index >=
                    snapshot.layers[reference->projection_index].views.size()) {
                return std::nullopt;
            }
            const XrCompositionLayerProjectionView& canonical =
                snapshot.layers[reference->projection_index]
                    .views[reference->view_index];
            if (!matching_projection_camera(
                    view.pose,
                    view.fov,
                    canonical.pose,
                    canonical.fov)) {
                return std::nullopt;
            }
        }
    }

    std::vector<xrfg::D3D12ReprojectionView> output(
        mapping.views.size());
    for (std::size_t view_index = 0;
         view_index < mapping.views.size();
         ++view_index) {
        const ProjectionViewReference& reference =
            mapping.views[view_index];
        if (reference.projection_index >= snapshot.layers.size() ||
            reference.view_index >=
                snapshot.layers[reference.projection_index].views.size()) {
            return std::nullopt;
        }
        const XrCompositionLayerProjectionView& source =
            snapshot.layers[reference.projection_index]
                .views[reference.view_index];
        xrfg::D3D12ReprojectionView& destination = output[view_index];
        destination.pose.orientation = {
            source.pose.orientation.x,
            source.pose.orientation.y,
            source.pose.orientation.z,
            source.pose.orientation.w,
        };
        destination.pose.position = {
            source.pose.position.x,
            source.pose.position.y,
            source.pose.position.z,
        };
            destination.fov = {
            source.fov.angleLeft,
            source.fov.angleRight,
            source.fov.angleUp,
            source.fov.angleDown,
        };
        destination.image_rect = {
            static_cast<std::uint32_t>(source.subImage.imageRect.offset.x),
            static_cast<std::uint32_t>(source.subImage.imageRect.offset.y),
            static_cast<std::uint32_t>(source.subImage.imageRect.extent.width),
            static_cast<std::uint32_t>(source.subImage.imageRect.extent.height),
        };
        destination.array_slice = source.subImage.imageArrayIndex;
        // DCS VR Control (0008): the view of the session's configuration,
        // for the visibility mask.
        destination.mask_view = reference.view_index < 2
            ? static_cast<std::uint32_t>(reference.view_index)
            : std::numeric_limits<std::uint32_t>::max();
    }
    return output;
}

// Whether two consecutive application frames can be paired.
//
// require_advancing_time is off in the deeper pipeline, and the reason is the
// same one that keeps the time out of the layout test below: the display time
// an application submits is its own label, not the layer's timeline and not a
// statement about content. MSFS 2024 runs its own frame timing and submits
// times that wander by whole display periods around the ones it is served -
// with the served sequence strictly increasing, 1373 of 1567 submitted times
// were values the layer never handed it, and 202 went backwards. Each of those
// frames was refused a pair and generated as a prime, with no synthetic at
// all: 13.9% of frames, up from 2.7% on the shallow pipeline, because a
// deeper pipeline puts more of that application's frames in flight.
//
// What the time was standing in for is checked properly elsewhere. That the
// current frame is the one after the previous is proven by the capture
// serials in D3D12FrameSynthesizer::submit_pair, which refuses anything that
// is neither the same capture nor the next one. And a degenerate interval
// cannot produce a bad midpoint, because the interpolation fraction falls
// back to one half outside 0.05-0.95.
[[nodiscard]] bool projection_snapshots_compatible(
    const ProjectionSnapshot& previous,
    const ProjectionSnapshot& current,
    bool require_advancing_time) noexcept {
    if (previous.environment_blend_mode != current.environment_blend_mode ||
        (require_advancing_time &&
         current.display_time <= previous.display_time) ||
        previous.layers.size() != current.layers.size()) {
        return false;
    }
    for (std::size_t layer_index = 0; layer_index < current.layers.size(); ++layer_index) {
        const ProjectionLayerSnapshot& left = previous.layers[layer_index];
        const ProjectionLayerSnapshot& right = current.layers[layer_index];
        if (left.layer_index != right.layer_index || left.space != right.space ||
            left.layer_flags != right.layer_flags || left.views.size() != right.views.size()) {
            return false;
        }
        for (std::size_t view_index = 0; view_index < right.views.size(); ++view_index) {
            if (!matching_sub_image(
                    left.views[view_index].subImage,
                    right.views[view_index].subImage)) {
                return false;
            }
        }
    }
    return true;
}

// A space/flag transition only invalidates the interpolation pair and can be
// re-primed on the current application frame. A layout transition changes the
// resources or regions consumed by generation and must cross the quarantine.
//
// A display time that does not advance is deliberately not tested here. It is
// not a layout change - it names no different swapchain, sub-image, view or
// blend mode - and it is not the layer's own timeline either. MSFS 2024
// derives the time it submits from the predicted time it was given, and it
// derives it non-monotonically: with the virtual clock made strictly
// increasing and verified so over 1281 consecutive waits, 287 of the 1280
// frames that application submitted still went backwards, by whole multiples
// of the display period. A pipelined application that reorders two frames in
// flight will do this, and no clock the layer hands it prevents it.
//
// Quarantining for it is also self-sustaining: the outage puts the
// application on the fail-open path, which produces the next non-advancing
// time, which starts the next outage. Captured MSFS 2024 sessions spent 3768
// of 3895 and 1176 of 1280 frames in structural quarantine that way,
// re-entering it faster than the one-second duration expires. Clearing
// continuity and priming again on this frame handles it for the cost of one
// prime.
[[nodiscard]] bool projection_resource_layout_compatible(
    const ProjectionSnapshot& previous,
    const ProjectionSnapshot& current) noexcept {
    if (previous.environment_blend_mode != current.environment_blend_mode ||
        previous.layers.size() != current.layers.size()) {
        return false;
    }
    for (std::size_t layer_index = 0; layer_index < current.layers.size();
         ++layer_index) {
        const ProjectionLayerSnapshot& left = previous.layers[layer_index];
        const ProjectionLayerSnapshot& right = current.layers[layer_index];
        if (left.layer_index != right.layer_index ||
            left.views.size() != right.views.size()) {
            return false;
        }
        for (std::size_t view_index = 0; view_index < right.views.size();
             ++view_index) {
            if (!matching_sub_image(
                    left.views[view_index].subImage,
                    right.views[view_index].subImage)) {
                return false;
            }
        }
    }
    return true;
}

struct ProjectionResourceDestination {
    XrSwapchain application_swapchain{XR_NULL_HANDLE};
    XrSwapchain destination_swapchain{XR_NULL_HANDLE};
};

[[nodiscard]] bool build_generated_frame_end_info(
    const XrFrameEndInfo* source,
    const ProjectionSnapshot& current_snapshot,
    bool synthetic,
    std::span<const ProjectionResourceDestination> destinations,
    GeneratedFrameEndInfo* output) {
    if (source == nullptr || output == nullptr || destinations.empty() ||
        source->layerCount == 0 || source->layers == nullptr ||
        current_snapshot.layers.empty()) {
        return false;
    }

    output->info = *source;
    output->layer_pointers.assign(
        source->layers,
        source->layers + source->layerCount);
    output->projections.reserve(current_snapshot.layers.size());

    for (std::size_t projection_index = 0;
         projection_index < current_snapshot.layers.size();
         ++projection_index) {
        const ProjectionLayerSnapshot& metadata = current_snapshot.layers[projection_index];
        if (metadata.layer_index >= source->layerCount) {
            return false;
        }
        const XrCompositionLayerBaseHeader* layer = source->layers[metadata.layer_index];
        if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            return false;
        }
        const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        if (projection->viewCount != metadata.views.size() || projection->views == nullptr) {
            return false;
        }
        ProjectionLayerCopy copy{};
        copy.layer_index = metadata.layer_index;
        copy.layer = *projection;
        copy.views.assign(
            projection->views,
            projection->views + projection->viewCount);
        for (std::size_t view_index = 0; view_index < copy.views.size(); ++view_index) {
            XrCompositionLayerProjectionView& view = copy.views[view_index];
            const auto destination = std::find_if(
                destinations.begin(),
                destinations.end(),
                [&](const ProjectionResourceDestination& candidate) {
                    return candidate.application_swapchain ==
                           view.subImage.swapchain;
                });
            if (destination == destinations.end() ||
                destination->destination_swapchain == XR_NULL_HANDLE) {
                return false;
            }
            view.subImage.swapchain = destination->destination_swapchain;
            if (synthetic) {
                // The V008 shader generates the synthetic image in B's camera
                // reference. Its projection metadata must therefore remain
                // B's render pose/FOV.
                view.next = nullptr;
            }
        }
        output->projections.push_back(std::move(copy));
        ProjectionLayerCopy& stored = output->projections.back();
        if (synthetic) {
            stored.layer.next = nullptr;
        }
        stored.layer.views = stored.views.data();
        const auto* stored_header =
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(&stored.layer);
        output->layer_pointers[metadata.layer_index] = stored_header;
    }
    output->info.layerCount =
        static_cast<std::uint32_t>(output->layer_pointers.size());
    output->info.layers = output->layer_pointers.data();
    return true;
}

[[nodiscard]] bool acquire_and_wait_private_image(
    SessionState* session,
    const std::shared_ptr<Dispatch>& dispatch,
    PrivateSwapchainState& image) noexcept {
    try {
        if (!dispatch || image.handle == XR_NULL_HANDLE ||
            dispatch->acquire_swapchain_image == nullptr ||
            dispatch->wait_swapchain_image == nullptr ||
            dispatch->release_swapchain_image == nullptr) {
            return false;
        }
        if (image.phase != PrivateOwnershipPhase::idle &&
            !release_private_image(session, dispatch, image)) {
            return false;
        }

        XrSwapchainImageAcquireInfo acquire_info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        std::uint32_t acquired_index = 0;
        const auto acquire_token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::private_swapchain_acquire,
            handle_value(image.handle),
            static_cast<std::uint64_t>(image.phase));
        const XrResult acquire_result = with_runtime_entry(session, [&] {
            return dispatch->acquire_swapchain_image(
                image.handle, &acquire_info, &acquired_index);
        });
        xrfg::bridge_flight_logger().end(
            acquire_token,
            xrfg::BridgeFlightOperation::private_swapchain_acquire,
            acquire_result,
            handle_value(image.handle),
            acquired_index,
            static_cast<std::uint64_t>(image.phase));
        if (XR_FAILED(acquire_result)) {
            return false;
        }
        image.acquired_index = acquired_index;
        image.phase = PrivateOwnershipPhase::acquired;

        XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait_info.timeout = XR_INFINITE_DURATION;
        const auto wait_token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::private_swapchain_wait,
            handle_value(image.handle),
            image.acquired_index,
            static_cast<std::uint64_t>(image.phase));
        const XrResult wait_result = with_runtime_entry(session, [&] {
            return dispatch->wait_swapchain_image(image.handle, &wait_info);
        });
        xrfg::bridge_flight_logger().end(
            wait_token,
            xrfg::BridgeFlightOperation::private_swapchain_wait,
            wait_result,
            handle_value(image.handle),
            image.acquired_index,
            static_cast<std::uint64_t>(image.phase));
        if (wait_result != XR_SUCCESS && wait_result != XR_SESSION_LOSS_PENDING) {
            return false;
        }
        image.phase = PrivateOwnershipPhase::waited;
        return true;
    } catch (...) {
        return false;
    }
}

enum class PreparedGenerationKind {
    none,
    prime,
    pair,
};

enum class GenerationPrepareReason : std::int64_t {
    ready = 0,
    empty_mappings = 1,
    reprojection_views_failed = 2,
    unknown_swapchain = 3,
    missing_generation = 4,
    missing_capture = 5,
    invalid_private_swapchain = 6,
    retire_previous_failed = 7,
    current_private_acquire_failed = 8,
    synthetic_private_acquire_failed = 9,
    synthesis_failed = 10,
    private_release_failed = 11,
    mixed_resource_transaction = 12,
    generated_end_info_failed = 13,
    exception = 14,
    cooldown_active = 15,
    presenter_unsafe_composition = 16,
    manual_disarmed = 17,
    structural_quarantine_active = 18,
    synthesis_busy = 19,
    // Retired in V328: a session that never takes a presenter now generates
    // a pipelined frame by adopting the held wait (submit_current_cycle).
    // Kept so the flight-log value stays unique.
    inline_only_pipelined = 20,
    // The application's next wait was forwarded and the runtime still holds
    // it un-begun, so the inline second cycle's own wait would block until
    // a begin that cannot come before this call returns. Passed through;
    // see SessionState::runtime_frame_waited_unbegun.
    inline_wait_outstanding = 21,
    // DCS Control (0029): an application wait for the presenter ran past its
    // bound; frames pass through until the latch is re-armed (see
    // xrfg::latency::GenerationStall).
    generation_stalled = 22,
};

[[nodiscard]] constexpr GenerationPrepareReason classify_synthesis_failure(
    HRESULT result) noexcept {
    return result == HRESULT_FROM_WIN32(ERROR_BUSY) ||
            result == DXGI_ERROR_WAS_STILL_DRAWING
        ? GenerationPrepareReason::synthesis_busy
        : GenerationPrepareReason::synthesis_failed;
}

static_assert(classify_synthesis_failure(DXGI_ERROR_WAS_STILL_DRAWING) ==
    GenerationPrepareReason::synthesis_busy);
struct PreparedGeneration {
    PreparedGenerationKind kind{PreparedGenerationKind::none};
    GenerationPrepareReason reason{GenerationPrepareReason::exception};
    XrSwapchain current_handle{XR_NULL_HANDLE};
    XrSwapchain synthetic_handle{XR_NULL_HANDLE};
    // The pair's second synthetic, where one was made: null otherwise.
    XrSwapchain extra_synthetic_handle{XR_NULL_HANDLE};
    // The synthesizer holding this pair's deferred current copy, so the
    // presenter can submit it once the synthetic frame has gone, and the
    // value that copy signals - which the flush needs by hand, because the
    // synthesiser's own latest value may belong to a later pair.
    std::shared_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    std::uint64_t copy_fence_value{};
    bool anchor_is_current{};
    // Set only when the release to the runtime is left to whoever hands the
    // frame over; the images stay acquired until then.
    std::shared_ptr<FrameGenerationSwapchainState> deferred_generation;
    PrivateSwapchainState* deferred_synthetic{};
    PrivateSwapchainState* deferred_extra_synthetic{};
    PrivateSwapchainState* deferred_current{};
    xrfg::D3D12FrameSynthesisTicket deferred_ticket{};
    // Where the pair's output becomes readable by the runtime, for the
    // presenter's readiness hold in the deeper pipeline and for the release
    // delay in 3X. Not set otherwise.
    Microsoft::WRL::ComPtr<ID3D12Fence> ready_fence;
    std::uint64_t ready_value{};
};

struct PreparedProjectionResource {
    XrSwapchain application_swapchain{XR_NULL_HANDLE};
    PreparedGeneration generation;
};

struct PreparedProjectionFrame {
    PreparedGenerationKind kind{PreparedGenerationKind::none};
    GenerationPrepareReason reason{GenerationPrepareReason::exception};
    XrSwapchain failed_swapchain{XR_NULL_HANDLE};
    std::vector<PreparedProjectionResource> resources;
    bool anchor_is_current{};
};

// DCS Control (0031): the cockpit mask of the frame the application submits
// with `display_time` (its XrFrameEndInfo::displayTime), or null: the export
// is off, nothing pairs, or the consumer could not be made. Never blocks.
[[nodiscard]] std::shared_ptr<xrfg::D3D12CockpitMaskFrame> acquire_cockpit_mask(
    SessionState& session, XrTime display_time) noexcept {
    if (!session.cockpit_mask_enabled || display_time <= 0) {
        return nullptr;
    }
    std::shared_ptr<xrfg::CockpitMaskConsumer> consumer;
    try {
        std::scoped_lock lock(session.cockpit_mask_mutex);
        if (!session.cockpit_mask && !session.cockpit_mask_tried && session.d3d12_device) {
            session.cockpit_mask_tried = true;
            auto created = std::make_shared<xrfg::CockpitMaskConsumer>();
            // DCS Control (0035): and the depth companion with [ofxr]
            // cockpit_depth.
            xrfg::CockpitMaskConsumerOptions consumer_options{};
            consumer_options.cockpit_depth = session.nvidia_options.cockpit_depth;
            // DCS Control (0036): and DCS's motion vectors with [ofxr]
            // dcs_motion (the NVIDIA backend's compositions read them).
            consumer_options.dcs_motion = session.nvidia_options.dcs_motion;
            // DCS Control (0049): and the HUD symbology with [ofxr]
            // hud_symbology.
            consumer_options.hud_symbology = session.nvidia_options.hud_symbology;
            // The consumer is the session's: the session outlives it.
            SessionState* const owner = &session;
            const HRESULT result = created->initialize(
                session.d3d12_device.Get(),
                [owner](std::int64_t code, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::cockpit_mask, code, a, b, c);
                    if (code == 15) { // DCS Control (0042): see mask_pairing_since_ns
                        owner->mask_pairing_cause = 15;
                        owner->mask_pairing_since_ns = std::max<std::int64_t>(
                            steady_nanoseconds(std::chrono::steady_clock::now()), 1);
                    }
                },
                consumer_options);
            if (SUCCEEDED(result)) {
                session.cockpit_mask = std::move(created);
            } else {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::cockpit_mask, 6,
                    static_cast<std::uint32_t>(result), 0, 0);
            }
        }
        consumer = session.cockpit_mask;
    } catch (...) {
        return nullptr;
    }
    if (!consumer) {
        return nullptr;
    }
    auto frame = consumer->acquire(static_cast<std::int64_t>(display_time));
    // DCS Control (0042): the first frame to pair a mask since a re-arm or a
    // mask stall's recovery (cockpit_mask result=16).
    if (frame && session.mask_pairing_since_ns.load(std::memory_order_relaxed) != 0) {
        const std::int64_t since = session.mask_pairing_since_ns.exchange(0);
        if (since != 0) {
            const std::int64_t now = steady_nanoseconds(std::chrono::steady_clock::now());
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::cockpit_mask, 16,
                static_cast<std::uint64_t>(std::max<std::int64_t>(now - since, 0) / 1'000'000),
                session.mask_pairing_cause.load(), 0);
        }
    }
    return frame;
}

// DCS Control (0043): the cockpit mask consumer's retired sets (mask, depth,
// motion) whose copies completed, dropped on every xrEndFrame once a consumer
// exists, frame generation on or off (acquire_cockpit_mask runs only while
// it is on). A fence read: never waits.
void drop_idle_cockpit_mask(SessionState& session) noexcept {
    std::shared_ptr<xrfg::CockpitMaskConsumer> consumer;
    try {
        std::scoped_lock lock(session.cockpit_mask_mutex);
        consumer = session.cockpit_mask;
    } catch (...) {
        return;
    }
    if (consumer) {
        consumer->drop_idle();
    }
}

[[nodiscard]] PreparedGeneration prepare_frame_generation(
    XrSwapchain application_swapchain,
    bool request_pair,
    std::span<const xrfg::D3D12ReprojectionView> current_source_views,
    float interpolation_fraction,
    // Where a second synthetic belongs, for a session that makes one.
    std::optional<float> extra_interpolation_fraction,
    bool release_at_handover_requested,
    // DCS Control (0031): the frame's XrFrameEndInfo::displayTime, which
    // pairs it with its cockpit mask.
    XrTime display_time) noexcept {
    PreparedGeneration output{};
    try {
        const auto state = find_swapchain(application_swapchain);
        if (!state) {
            output.reason = GenerationPrepareReason::unknown_swapchain;
            return output;
        }

        std::scoped_lock call_lock(state->call_mutex);
        std::shared_ptr<FrameGenerationSwapchainState> generation;
        std::optional<xrfg::D3D12HistoryCaptureTicket> capture;
        std::shared_ptr<const xrfg::DlssMotionVectorSet> motion_vectors;
        {
            std::scoped_lock lock(state->mutex);
            generation = state->frame_generation;
            capture = state->last_released_capture;
            motion_vectors = state->last_released_motion_vectors;
        }
        if (!generation || !generation->synthesizer) {
            output.reason = GenerationPrepareReason::missing_generation;
            return output;
        }
        if (!capture) {
            output.reason = GenerationPrepareReason::missing_capture;
            return output;
        }
        const std::size_t current_slot = generation->current_slot;
        PrivateSwapchainState& current_image =
            generation->current[current_slot];
        const std::size_t synthetic_slot = generation->synthetic_slot;
        PrivateSwapchainState& synthetic_image =
            generation->synthetic[synthetic_slot];
        if (current_image.handle == XR_NULL_HANDLE ||
            synthetic_image.handle == XR_NULL_HANDLE ||
            generation->current_images_per_slot == 0 ||
            generation->synthetic_images_per_slot == 0) {
            output.reason = GenerationPrepareReason::invalid_private_swapchain;
            return output;
        }
        // The second synthetic takes the ring's other slot. Without one to
        // take, the pair is an ordinary pair.
        const std::size_t extra_slot =
            (synthetic_slot + 1) % generation->synthetic_slot_count;
        PrivateSwapchainState& extra_image = generation->synthetic[extra_slot];
        const bool request_extra = request_pair &&
            extra_interpolation_fraction.has_value() &&
            extra_slot != synthetic_slot &&
            extra_image.handle != XR_NULL_HANDLE;

        if (!request_pair) {
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            const HRESULT retire_result = generation->synthesizer->retire_previous();
            if (FAILED(retire_result)) {
                output.reason = GenerationPrepareReason::retire_previous_failed;
                return output;
            }
        }

        if (!acquire_and_wait_private_image(
                state->session.get(),
                state->session->dispatch,
                current_image)) {
            output.reason = GenerationPrepareReason::current_private_acquire_failed;
            if (request_pair) {
                std::scoped_lock gpu_lock(state->session->gpu_mutex);
                static_cast<void>(generation->synthesizer->retire_previous());
            }
            return output;
        }

        if (request_pair &&
            !acquire_and_wait_private_image(
                state->session.get(),
                state->session->dispatch,
                synthetic_image)) {
            output.reason =
                GenerationPrepareReason::synthetic_private_acquire_failed;
            static_cast<void>(release_private_image(
                state->session.get(),
                state->session->dispatch,
                current_image));
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            static_cast<void>(generation->synthesizer->retire_previous());
            return output;
        }

        if (request_extra &&
            !acquire_and_wait_private_image(
                state->session.get(),
                state->session->dispatch,
                extra_image)) {
            output.reason =
                GenerationPrepareReason::synthetic_private_acquire_failed;
            static_cast<void>(release_private_image(
                state->session.get(),
                state->session->dispatch,
                synthetic_image));
            static_cast<void>(release_private_image(
                state->session.get(),
                state->session->dispatch,
                current_image));
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            static_cast<void>(generation->synthesizer->retire_previous());
            return output;
        }

        // Both private images are acquired. The runtime made them safe to
        // write on the queue the application supplied, which is not the one
        // about to write them, so carry that guarantee across before any
        // synthesis is queued.
        if (state->session->d3d12_synthesis_queue) {
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            static_cast<void>(
                generation->synthesizer->synchronize_producer_queue(
                    runtime_queue(*state->session)));
        }

        const std::uint32_t current_destination_index =
            static_cast<std::uint32_t>(current_slot) *
                generation->current_images_per_slot +
            current_image.acquired_index;
        const std::uint32_t synthetic_destination_index =
            static_cast<std::uint32_t>(synthetic_slot) *
                generation->synthetic_images_per_slot +
            synthetic_image.acquired_index;
        std::optional<xrfg::D3D12ExtraSynthetic> extra_synthetic;
        if (request_extra) {
            extra_synthetic = xrfg::D3D12ExtraSynthetic{
                static_cast<std::uint32_t>(extra_slot) *
                        generation->synthetic_images_per_slot +
                    extra_image.acquired_index,
                *extra_interpolation_fraction};
        }

        // Deferring the current copy keeps a full-resolution copy the
        // synthetic never reads off its critical path, but it only works where
        // the copy's destination is read after flush_current_copy. The D3D11
        // interop's publish is read before it: it moves both results back
        // across to the application's D3D11 images while the copy is still an
        // unsubmitted command list, so it publishes the previous pair's B as
        // this pair's current frame. The headset then runs forward to the
        // midpoint and back a whole pair, every pair, which reads as doubling
        // that scales with motion and disappears wherever the scene is still.
        //
        // The deeper pipeline does not defer either, for the opposite reason.
        // Deferring existed to keep the copy off the critical path of a
        // synthetic that had no slack; the depth gives it a whole display
        // period of slack, so there is nothing left to protect. What deferring
        // costs instead is an asymmetry between the two halves of a pair: the
        // synthetic's pixels exist milliseconds before its hand-over, while
        // the real frame's do not exist until the synthetic is handed over and
        // then have to cross a queue boundary to reach the runtime. Submitted
        // inline both halves are written and signalled together, and the
        // consumer-queue join for the current image is not needed at all.
        const bool defer_current_copy = generation->interop == nullptr &&
            !state->session->deep_pipeline;
        // DCS Control (0031): this frame's cockpit mask (a copy queued on a
        // queue of its own; the synthesis waits for it on the GPU).
        std::shared_ptr<xrfg::D3D12CockpitMaskFrame> cockpit_mask =
            acquire_cockpit_mask(*state->session, display_time);
        xrfg::D3D12FrameSynthesisTicket ticket{};
        const auto debug_marker = request_pair && xrfg::bridge_flight_logger().enabled() &&
                state->session->fps_overlay
            ? state->session->fps_overlay->marker_placement()
            : std::nullopt;
        HRESULT submit_result = E_UNEXPECTED;
        const xrfg::BridgeFlightOperation synthesis_operation = request_pair
            ? xrfg::BridgeFlightOperation::synthesis_pair
            : xrfg::BridgeFlightOperation::synthesis_prime;
        const auto synthesis_token = xrfg::bridge_flight_logger().begin(
            synthesis_operation,
            handle_value(application_swapchain),
            capture->serial,
            (static_cast<std::uint64_t>(
                 synthetic_destination_index) << 32) |
                current_destination_index);
        // DCS Control (0059): where a slow submission's time went (slow_step
        // result=7): the GPU lock, the D3D11 interop's preparation, the
        // synthesizer's submission, the interop's publish.
        const auto synthesis_entered = std::chrono::steady_clock::now();
        auto synthesis_locked = synthesis_entered;
        auto synthesis_prepared = synthesis_entered;
        auto synthesis_submitted = synthesis_entered;
        {
            std::scoped_lock gpu_lock(state->session->gpu_mutex);
            synthesis_locked = std::chrono::steady_clock::now(); // 0059
            log_completed_nvidia_gpu_timings(
                &state->session->layer_gpu_ns,
                &state->session->layer_optical_flow_ns,
                generation->synthesizer,
                &state->session->layer_synthesis_gpu_ns); // DCS Control (0032)
            if (generation->interop) {
                submit_result =
                    generation->interop->prepare_synthesis();
            }
            synthesis_prepared = std::chrono::steady_clock::now(); // 0059
            // DCS VR Control (0008): the visibility masks, when they changed.
            if (const std::uint32_t mask_version =
                    refresh_visibility_masks(*state->session);
                mask_version != 0 &&
                generation->visibility_mask_version != mask_version) {
                std::array<std::vector<float>, 2> masks;
                {
                    std::scoped_lock mask_lock(state->session->visibility_mask_mutex);
                    masks = state->session->visibility_masks;
                }
                for (std::uint32_t view = 0; view < masks.size(); ++view) {
                    static_cast<void>(generation->synthesizer->set_visibility_mask(
                        view, masks[view]));
                }
                generation->visibility_mask_version = mask_version;
            }
            // DCS VR Control (0010): the Windows cursor as this frame goes
            // in (the layer runs in the game's process). DCS Control (0042):
            // only while the game is in the foreground: a mouse used in
            // another window moves no cursor of the game's, and must not set
            // the detection off.
            DWORD foreground_process = 0;
            if (HWND foreground = state->session->smooth_cursor ? GetForegroundWindow() : nullptr;
                foreground != nullptr) {
                GetWindowThreadProcessId(foreground, &foreground_process);
            }
            if (state->session->smooth_cursor &&
                foreground_process == GetCurrentProcessId()) {
                POINT pointer{};
                if (GetCursorPos(&pointer)) {
                    generation->synthesizer->note_cursor_position(
                        pointer.x, pointer.y, GetTickCount64());
                }
            }
            if (!generation->interop || SUCCEEDED(submit_result)) {
                // DCS Control (0031): for this submission only.
                generation->synthesizer->set_cockpit_mask(std::move(cockpit_mask));
                submit_result = request_pair
                                    ? generation->synthesizer->submit_pair(
                                          *capture,
                                          current_source_views,
                                          current_source_views,
                                          synthetic_destination_index,
                                          current_destination_index,
                                          &ticket,
                                          debug_marker,
                                          motion_vectors,
                                          defer_current_copy,
                                          interpolation_fraction,
                                          extra_synthetic)
                                    : generation->synthesizer->submit_prime(
                                          *capture,
                                          current_source_views,
                                          current_destination_index,
                                          &ticket,
                                          motion_vectors);
            }
            synthesis_submitted = std::chrono::steady_clock::now(); // 0059
            if (SUCCEEDED(submit_result) && generation->interop) {
                const auto publish_token = xrfg::bridge_flight_logger().begin(
                    xrfg::BridgeFlightOperation::d3d11_publish,
                    handle_value(application_swapchain),
                    current_destination_index,
                    request_pair ? synthetic_destination_index
                                 : std::numeric_limits<std::uint32_t>::max());
                const HRESULT publish_result =
                    generation->interop->publish(
                        current_destination_index,
                        request_pair
                            ? std::optional<std::uint32_t>(
                                  synthetic_destination_index)
                            : std::nullopt,
                        extra_synthetic
                            ? std::optional<std::uint32_t>(
                                  extra_synthetic->destination_index)
                            : std::nullopt);
                xrfg::bridge_flight_logger().end(
                    publish_token,
                    xrfg::BridgeFlightOperation::d3d11_publish,
                    publish_result,
                    handle_value(application_swapchain),
                    current_destination_index,
                    request_pair ? synthetic_destination_index
                                 : std::numeric_limits<std::uint32_t>::max());
                if (FAILED(publish_result)) {
                    static_cast<void>(generation->synthesizer->retire_previous());
                    submit_result = publish_result;
                }
            }
        }
        xrfg::bridge_flight_logger().end(
            synthesis_token,
            synthesis_operation,
            submit_result,
            ticket.previous_serial,
            ticket.current_serial,
            ticket.fence_value);
        // DCS Control (0059): slow_step result=7, from 20 ms; see
        // bridge_flight_logger.hpp.
        {
            const auto synthesis_left = std::chrono::steady_clock::now();
            const auto ms = [](std::chrono::steady_clock::duration span) {
                return std::min<std::uint64_t>(
                    static_cast<std::uint64_t>(std::max<std::int64_t>(0,
                        std::chrono::duration_cast<std::chrono::milliseconds>(span).count())),
                    0xFFFFU);
            };
            if (synthesis_left - synthesis_entered >= std::chrono::milliseconds(20)) {
                log_slow_step(
                    7,
                    synthesis_entered,
                    handle_value(application_swapchain),
                    ms(synthesis_locked - synthesis_entered) |
                        (ms(synthesis_prepared - synthesis_locked) << 16) |
                        (ms(synthesis_submitted - synthesis_prepared) << 32) |
                        (ms(synthesis_left - synthesis_submitted) << 48));
            }
        }

        // The runtime orders its use of these swapchain images against the
        // binding queue (runtime_queue): a release marks "complete as of
        // here" on it. So when synthesis ran on a queue of its own, the
        // binding queue has to wait for it immediately before the release,
        // or the mark says complete before the pixels exist.
        //
        // Where that join and release go depends on whose queue the runtime
        // has. Everything on it is first in, first out, and it is also where
        // the runtime marks each submission at xrEndFrame - the point the
        // compositor waits for before it can use the frame.
        //
        // With the layer's own binding queue they wait for the hand-over, on
        // the presenter. Joined here instead, the wait for this pair's
        // synthesis would sit on that queue ahead of the previous pair's
        // synthetic hand-over, which follows this call, and the previous
        // synthetic would become visible only once this pair's synthesis -
        // queued behind the game's frame - had finished. Measured on Hogwarts
        // Legacy (V307): 124 synthetics lost that way, their marks clearing
        // 8.5 ms after submission. At the hand-over the only thing ahead of
        // the frame is its own join, and the readiness hold has already seen
        // that synthesis finish.
        //
        // With the application's queue (no binding queue, or D3D11, whose
        // immediate context must not be driven from the presenter thread)
        // they stay here, where the mark lands before anything of the game's
        // next frame.
        const bool release_at_handover = release_at_handover_requested &&
            generation->interop == nullptr &&
            SUCCEEDED(submit_result);
        bool synthetic_released = true;
        bool current_released = true;
        if (!release_at_handover) {
            if (state->session->d3d12_synthesis_queue &&
                SUCCEEDED(submit_result)) {
                static_cast<void>(
                    generation->synthesizer->synchronize_consumer_queue(
                        runtime_queue(*state->session),
                        ticket));
            }
            if (request_pair) {
                synthetic_released = release_private_image(
                    state->session.get(),
                    state->session->dispatch,
                    synthetic_image);
            }
            if (request_extra) {
                synthetic_released = release_private_image(
                    state->session.get(),
                    state->session->dispatch,
                    extra_image) && synthetic_released;
            }
            current_released = release_private_image(
                state->session.get(),
                state->session->dispatch,
                current_image);
            if (state->session->d3d12_synthesis_queue &&
                SUCCEEDED(submit_result)) {
                // One mark for the pair: both images were released at the
                // same point in the queue. b is the capture serial, c is 3
                // for a pair and 1 for a prime.
                signal_join_probe(
                    state->session.get(),
                    913,
                    ticket.current_serial,
                    request_pair ? 3u : 1u);
            }
        }

        if (FAILED(submit_result)) {
            output.reason = classify_synthesis_failure(submit_result);
            if (request_pair) {
                std::scoped_lock gpu_lock(state->session->gpu_mutex);
                static_cast<void>(generation->synthesizer->retire_previous());
            }
            return output;
        }

        output.anchor_is_current = true;
        output.current_handle = current_image.handle;
        output.synthetic_handle = synthetic_image.handle;
        if (request_extra) {
            output.extra_synthetic_handle = extra_image.handle;
        }
        if (current_released && synthetic_released) {
            // Hand the next frame the other slot, so it can release its output
            // while this one is still un-retired behind the presenter.
            generation->current_slot =
                (current_slot + 1) % kCurrentSlotCount;
            // Only a pair touches the synthetic, so only a pair advances it.
            // With one slot this is a no-op and the synthetic stays shared,
            // which is correct at the shallow admission bound.
            if (request_pair) {
                generation->synthetic_slot =
                    (synthetic_slot + (request_extra ? 2 : 1)) %
                    generation->synthetic_slot_count;
            }
            // Only a deferred copy leaves anything to do after the
            // synthetic reaches the runtime. A prime always submits inline,
            // and so does a pair in the deeper pipeline.
            if (request_pair && defer_current_copy) {
                output.synthesizer = generation->synthesizer;
                output.copy_fence_value = ticket.fence_value;
            }
            // The value that says this pair's output exists. On D3D11 that is
            // the publish copy on the application's context, not synthesis:
            // the runtime reads the D3D11 images the copy writes. Both
            // accessors hand back a fence the presenter can poll without
            // either object's lock.
            // And 3X, where the release delay is steered on it, and adaptive
            // 2X/3X in either shape, which times the application's work by
            // it (DCS VR Control).
            if (request_pair &&
                (state->session->deep_pipeline ||
                 state->session->frames_per_application_frame > 2 ||
                 state->session->adaptive_active.load())) {
                if (generation->interop) {
                    std::uint64_t published = 0;
                    if (SUCCEEDED(generation->interop->publication_fence(
                            output.ready_fence.ReleaseAndGetAddressOf(),
                            &published))) {
                        output.ready_value = published;
                    }
                } else if (SUCCEEDED(generation->synthesizer->completion_fence(
                               output.ready_fence.ReleaseAndGetAddressOf()))) {
                    output.ready_value = ticket.synthetic_fence_value != 0
                        ? ticket.synthetic_fence_value
                        : ticket.fence_value;
                }
            }
            if (release_at_handover) {
                // Slot addresses stay valid for as long as the generation
                // state lives, which the shared pointer guarantees. Whether
                // the slot is free to reuse is still decided by retirement:
                // a submission retires only after its downstream xrEndFrame,
                // and that comes after this release.
                output.deferred_generation = generation;
                output.deferred_current = &current_image;
                output.deferred_synthetic =
                    request_pair ? &synthetic_image : nullptr;
                output.deferred_extra_synthetic =
                    request_extra ? &extra_image : nullptr;
                output.deferred_ticket = ticket;
            }
            output.kind = request_pair ? PreparedGenerationKind::pair
                                       : PreparedGenerationKind::prime;
            output.reason = GenerationPrepareReason::ready;
        } else {
            output.reason = GenerationPrepareReason::private_release_failed;
        }

        return output;
    } catch (...) {
        output.reason = GenerationPrepareReason::exception;
        return output;
    }
}


// Where the synthetic belongs between the previous capture and the current
// one, given that the presenter shows it one display period before the
// current frame. The scene should therefore be as it was one period before
// the current capture:
//
//     fraction = 1 - period / (current_time - previous_time)
//
// Two display periods between captures - an application running at exactly
// half the display rate - gives 0.5, which is what the synthesis shader used
// unconditionally. Anywhere else 0.5 puts the synthetic at the wrong instant,
// and since the error follows the application's frame interval it moves every
// frame instead of being a constant nobody would notice.
//
// Half is also the right answer when the inputs cannot support anything
// better: no previous snapshot, no observed display period, or an interval
// that is not a plausible cadence. Those are the cases where extrapolating
// would be worse than the old fixed behaviour.
//
// With `frames` submissions per application frame there are frames - 1
// synthetics, and synthetic `index`, counted from the first one shown, goes
// out frames - 1 - index periods before the current frame. The fixed answer
// is then (index + 1) / frames - thirds, for 3X - which is also what the
// formula gives at the exact cadence.
//
// DCS Control (0029): the display times compared are the virtual ones the
// application was told, whole periods apart, so this gave the fixed answer
// even after a late application frame whose content is further from the
// previous one's. Off the regular cadence the interval is taken from when
// the application was released for each frame, measured
// (xrfg::latency::measured_interpolation_fraction); on it, or with no such
// measurement, the answer is as before.
// DCS Control (0032): `own_cadence` - a frame of adaptive cadence, whose
// cadence `frames` is its own: off the measured interval, the fixed answer
// k / frames. Its told interval also carries the slots the presenter lost
// before it, which fall between earlier frames, not between this one and
// the one before.
[[nodiscard]] float display_interpolation_fraction(
    const std::shared_ptr<SessionState>& state,
    const std::optional<ProjectionSnapshot>& previous_snapshot,
    const ProjectionSnapshot& current_snapshot,
    std::uint32_t frames,
    std::uint32_t index,
    bool own_cadence) noexcept {
    const float kFixedMidpoint =
        static_cast<float>(index + 1) / static_cast<float>(frames);
    const XrDuration periods_before_current =
        static_cast<XrDuration>(frames) - 1 - static_cast<XrDuration>(index);
    if (!state || !previous_snapshot) {
        return kFixedMidpoint;
    }
    XrDuration period = 0;
    {
        std::scoped_lock lock(state->mutex);
        period = state->minimum_runtime_display_period;
    }
    if (const auto measured = xrfg::latency::measured_interpolation_fraction(
            previous_snapshot->released_at_ns,
            current_snapshot.released_at_ns,
            static_cast<xrfg::latency::Nanoseconds>(period),
            frames,
            index,
            previous_snapshot->frames)) { // DCS Control (0040)
        return *measured;
    }
    if (own_cadence) {
        return kFixedMidpoint;
    }
    const XrTime interval =
        current_snapshot.display_time - previous_snapshot->display_time;
    // An interval no longer than the synthetics need cannot hold them at all,
    // and one wider than twice the cadence says the pairing has already lost
    // it: one period and four, for a pair.
    if (period <= 0 ||
        interval <= period * (static_cast<XrDuration>(frames) - 1) ||
        interval > period * static_cast<XrDuration>(frames) * 2) {
        return kFixedMidpoint;
    }
    return 1.0F - static_cast<float>(period * periods_before_current) /
                      static_cast<float>(interval);
}

// DCS Control (0057): 0037's content time (`[ofxr] content_time_fraction`)
// and 0039's slot clock (`[ofxr] slot_content_time`) are gone: a synthetic is
// placed by the answer above, as it was with both keys off.
[[nodiscard]] float synthetic_interpolation_fraction(
    const std::shared_ptr<SessionState>& state,
    const std::optional<ProjectionSnapshot>& previous_snapshot,
    const ProjectionSnapshot& current_snapshot,
    std::uint32_t frames = 2,
    std::uint32_t index = 0,
    bool own_cadence = false) noexcept {
    return display_interpolation_fraction(
        state, previous_snapshot, current_snapshot, frames, index, own_cadence);
}
[[nodiscard]] PreparedProjectionFrame prepare_projection_frame(
    const ProjectionSnapshot& snapshot,
    std::span<const ProjectionResourceMapping> mappings,
    bool request_pair,
    float interpolation_fraction,
    std::optional<float> extra_interpolation_fraction,
    bool release_at_handover) noexcept {
    PreparedProjectionFrame output{};
    try {
        if (mappings.empty()) {
            output.reason = GenerationPrepareReason::empty_mappings;
            return output;
        }
        const PreparedGenerationKind expected_kind = request_pair
            ? PreparedGenerationKind::pair
            : PreparedGenerationKind::prime;
        bool all_expected_kind = true;
        bool all_anchor_current = true;
        output.resources.reserve(mappings.size());
        for (const ProjectionResourceMapping& mapping : mappings) {
            const auto reprojection_views =
                build_reprojection_views(snapshot, mapping);
            if (!reprojection_views) {
                output.reason = GenerationPrepareReason::reprojection_views_failed;
                output.failed_swapchain = mapping.application_swapchain;
                return output;
            }
            PreparedGeneration generation = prepare_frame_generation(
                mapping.application_swapchain,
                request_pair,
                std::span<const xrfg::D3D12ReprojectionView>(
                    reprojection_views->data(),
                    reprojection_views->size()),
                interpolation_fraction,
                extra_interpolation_fraction,
                release_at_handover,
                snapshot.display_time); // DCS Control (0031)
            all_expected_kind =
                all_expected_kind && generation.kind == expected_kind;
            all_anchor_current =
                all_anchor_current && generation.anchor_is_current;
            if (generation.reason != GenerationPrepareReason::ready &&
                output.failed_swapchain == XR_NULL_HANDLE) {
                output.reason = generation.reason;
                output.failed_swapchain = mapping.application_swapchain;
            }
            output.resources.push_back({
                mapping.application_swapchain,
                generation,
            });
        }
        output.kind = all_expected_kind
            ? expected_kind
            : PreparedGenerationKind::none;
        output.anchor_is_current = all_anchor_current;
        if (all_expected_kind) {
            output.reason = GenerationPrepareReason::ready;
        } else if (output.failed_swapchain == XR_NULL_HANDLE) {
            output.reason = GenerationPrepareReason::mixed_resource_transaction;
        }
        return output;
    } catch (...) {
        output.reason = GenerationPrepareReason::exception;
        return output;
    }
}

// DCS Control (0032): the same lookup as latest_pending_application_period
// below (see there for why it is made this way), returning the whole record:
// the frame's cadence with its period.
[[nodiscard]] std::optional<PendingApplicationFrame> latest_pending_application_frame(
    const std::shared_ptr<SessionState>& state,
    XrTime display_time,
    bool consume_in_submission_order) noexcept {
    try {
        std::scoped_lock lock(state->mutex);
        if (consume_in_submission_order) {
            return state->pending_frames.empty()
                ? std::nullopt
                : std::optional<PendingApplicationFrame>{
                      state->pending_frames.front()};
        }
        if (state->pending_frames.size() == 1) {
            return state->pending_frames.front();
        }
        const auto frame = std::find_if(
            state->pending_frames.begin(),
            state->pending_frames.end(),
            [display_time](const PendingApplicationFrame& candidate) {
                return candidate.display_time == display_time;
            });
        if (frame == state->pending_frames.end()) {
            return std::nullopt;
        }
        return *frame;
    } catch (...) {
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<XrDuration> latest_pending_application_period(
    const std::shared_ptr<SessionState>& state,
    XrTime display_time,
    bool consume_in_submission_order) noexcept {
    try {
        std::scoped_lock lock(state->mutex);
        if (consume_in_submission_order) {
            return state->pending_frames.empty()
                ? std::nullopt
                : std::optional<XrDuration>{
                      state->pending_frames.front().display_period};
        }
        // xrEndFrame::displayTime is an application-selected presentation
        // time, not an identity token for the preceding xrWaitFrame. UEVR's
        // Native Stereo Fix deliberately submits an older pipelined render
        // state while keeping a strictly sequential wait/begin/end call chain.
        // When exactly one wait is outstanding, call order identifies the
        // frame unambiguously even if those two times differ.
        if (state->pending_frames.size() == 1) {
            return state->pending_frames.front().display_period;
        }
        // With more than one outstanding, the label has to name one of them,
        // and any of them will do. DCS World waits from its own thread and
        // keeps two waits in flight, so the frame it ends is always the older
        // of the two - inline that shows up as an overlapping wait and is
        // consumed in submission order, but under the presenter the wait is
        // answered virtually and nothing marks the overlap, so this lookup is
        // what decides whether the frame pairs. Requiring the newest pending
        // frame here left every DCS frame primed and none generated.
        // consume_application_frame drops everything up to the match, so the
        // two stay in step.
        const auto frame = std::find_if(
            state->pending_frames.begin(),
            state->pending_frames.end(),
            [display_time](const PendingApplicationFrame& candidate) {
                return candidate.display_time == display_time;
            });
        if (frame == state->pending_frames.end()) {
            return std::nullopt;
        }
        return frame->display_period;
    } catch (...) {
        return std::nullopt;
    }
}

[[nodiscard]] XrTime generation_resume_time(XrTime display_time) noexcept {
    constexpr XrTime maximum_time = std::numeric_limits<XrTime>::max();
    if (display_time > maximum_time - kGenerationCooldownDuration) {
        return maximum_time;
    }
    return display_time + kGenerationCooldownDuration;
}

void schedule_generation_quarantine(
    const std::shared_ptr<SessionState>& state,
    GenerationQuarantineReason reason,
    std::uint64_t detail) noexcept {
    if (!state) {
        return;
    }
    try {
        const auto deadline =
            std::chrono::steady_clock::now() + kStructuralQuarantineDuration;
        {
            std::scoped_lock lock(state->mutex);
            if (deadline > state->generation_resume_wall_time) {
                state->generation_resume_wall_time = deadline;
            }
            state->previous_projection.reset();
        }
        state->generation_steady_state_established = false;
        {
            std::scoped_lock lock(state->presenter_mutex);
            state->presenter_last_frame.reset();
            state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::continuity_reset,
            static_cast<std::int64_t>(reason),
            handle_value(state->handle),
            detail,
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    kStructuralQuarantineDuration)
                    .count()));
    } catch (...) {
    }
}

void clear_generation_continuity(
    const std::shared_ptr<SessionState>& state) noexcept {
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::continuity_reset,
        0,
        state ? handle_value(state->handle) : 0);
    try {
        {
            std::scoped_lock lock(state->mutex);
            state->previous_projection.reset();
        }
        for (const auto& swapchain : find_swapchains(state)) {
            std::scoped_lock call_lock(swapchain->call_mutex);
            std::shared_ptr<FrameGenerationSwapchainState> generation;
            {
                std::scoped_lock lock(swapchain->mutex);
                generation = swapchain->frame_generation;
            }
            if (!generation || !generation->synthesizer) {
                continue;
            }
            std::scoped_lock gpu_lock(state->gpu_mutex);
            static_cast<void>(generation->synthesizer->retire_previous());
        }
    } catch (...) {
    }
}

void enter_generation_quarantine(
    const std::shared_ptr<SessionState>& state,
    GenerationQuarantineReason reason,
    std::uint64_t detail) noexcept {
    schedule_generation_quarantine(state, reason, detail);
    clear_generation_continuity(state);
}

[[nodiscard]] bool should_quarantine_generation_failure(
    GenerationPrepareReason reason) noexcept {
    switch (reason) {
        case GenerationPrepareReason::reprojection_views_failed:
        case GenerationPrepareReason::unknown_swapchain:
        case GenerationPrepareReason::invalid_private_swapchain:
        case GenerationPrepareReason::retire_previous_failed:
        case GenerationPrepareReason::synthesis_failed:
        case GenerationPrepareReason::mixed_resource_transaction:
        case GenerationPrepareReason::generated_end_info_failed:
        case GenerationPrepareReason::exception:
        case GenerationPrepareReason::presenter_unsafe_composition:
            return true;
        default:
            return false;
    }
}

struct InternalCycleResult {
    XrResult result{XR_SUCCESS};
    std::chrono::steady_clock::duration wait_elapsed{};
    XrDuration predicted_display_period{};
    bool completed{};
};

// adopted_frame_state: the application's forwarded wait the runtime still
// holds un-begun. Asking the runtime for another frame would block until that
// one is begun, which the application cannot do before this call returns, so
// the cycle begins it instead and the application's next xrBeginFrame takes
// a fresh wait (application_begin_needs_wait). Same pacing - one runtime
// wait per application frame - moved from here to the application's begin.
[[nodiscard]] InternalCycleResult submit_current_cycle(
    const std::shared_ptr<SessionState>& state,
    const XrFrameEndInfo& current_end_info,
    std::optional<XrFrameState> adopted_frame_state = std::nullopt,
    // The frame is a synthetic: 3X runs one cycle for its second synthetic
    // before the one for the real frame.
    bool synthetic = false) {
    InternalCycleResult output{};
    if (state->dispatch->wait_frame == nullptr ||
        state->dispatch->begin_frame == nullptr ||
        state->dispatch->end_frame == nullptr) {
        return output;
    }

    XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frame_state{XR_TYPE_FRAME_STATE};
    if (adopted_frame_state) {
        frame_state = *adopted_frame_state;
        frame_state.next = nullptr;
        output.predicted_display_period = frame_state.predictedDisplayPeriod;
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            501,
            static_cast<std::uint64_t>(frame_state.predictedDisplayTime),
            static_cast<std::uint64_t>(frame_state.predictedDisplayPeriod),
            frame_state.shouldRender);
    } else {
        const auto wait_token = xrfg::bridge_flight_logger().begin(
            xrfg::BridgeFlightOperation::internal_wait_frame,
            handle_value(state->handle));
        const auto wait_started = std::chrono::steady_clock::now();
        const XrResult wait_result = with_runtime_entry_for_wait(state, [&] {
            return state->dispatch->wait_frame(
                state->handle, &wait_info, &frame_state);
        });
        output.wait_elapsed = std::chrono::steady_clock::now() - wait_started;
        output.predicted_display_period = frame_state.predictedDisplayPeriod;
        xrfg::bridge_flight_logger().end(
            wait_token,
            xrfg::BridgeFlightOperation::internal_wait_frame,
            wait_result,
            static_cast<std::uint64_t>(frame_state.predictedDisplayTime),
            static_cast<std::uint64_t>(frame_state.predictedDisplayPeriod),
            frame_state.shouldRender);
        if (XR_FAILED(wait_result)) {
            return output;
        }
    }

    XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
    const auto begin_token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::internal_begin_frame,
        handle_value(state->handle));
    const XrResult begin_result = with_runtime_entry(state, [&] {
        return state->dispatch->begin_frame(state->handle, &begin_info);
    });
    xrfg::bridge_flight_logger().end(
        begin_token,
        xrfg::BridgeFlightOperation::internal_begin_frame,
        begin_result,
        static_cast<std::uint64_t>(frame_state.predictedDisplayTime));
    if (XR_FAILED(begin_result)) {
        output.result = begin_result;
        return output;
    }

    XrFrameEndInfo submitted = current_end_info;
    submitted.next = nullptr;
    submitted.displayTime = frame_state.predictedDisplayTime;
    if (frame_state.shouldRender == XR_FALSE) {
        submitted.layerCount = 0;
        submitted.layers = nullptr;
    }

    const auto end_token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::internal_end_frame,
        handle_value(state->handle),
        static_cast<std::uint64_t>(submitted.displayTime),
        submitted.layerCount);
    // DCS VR Control (0008): see translate_lazy_swapchains.
    LazyTranslation lazy_translation;
    const XrFrameEndInfo* const downstream =
        translate_lazy_swapchains(*state, &submitted, lazy_translation);
    join_runtime_queue_to_application(
        state.get(), state->app_end_frame_release_value);
    const XrResult end_result = with_runtime_entry(state, [&] {
        return state->fps_overlay
            ? state->fps_overlay->end_frame(downstream, synthetic)
            : state->dispatch->end_frame(state->handle, downstream);
    });
    xrfg::bridge_flight_logger().end(
        end_token,
        xrfg::BridgeFlightOperation::internal_end_frame,
        end_result,
        static_cast<std::uint64_t>(submitted.displayTime),
        submitted.layerCount,
        frame_state.shouldRender);
    if (XR_FAILED(end_result)) {
        output.result = end_result;
        return output;
    }

    output.completed = true;
    return output;
}


// The presenter exists because some runtimes do not pace xrWaitFrame. The
// layer submits two frames per application frame and they must land one
// display period apart; a runtime that returns the wait immediately leaves
// both in the same scanout window and the compositor discards one, so the
// headset shows half rate while the GPU does all of the synthesis work.
//
// Inferring that from the application's threading - whether its second wait
// lands inside the previous frame, twice in a row - reads a property of the
// application under load rather than of the runtime. It moves with scene
// cost, and because the promotion latches the first time the race resolves,
// a session can run un-paced indefinitely and then engage the moment the
// view happens to get cheap. Measuring the runtime does not have that
// problem: how long its wait blocks is the same whether the headset is
// pointed at the floor or at a city.
//
// Scoped to SteamVR, like the throttle detector it sits beside. The two are
// the same runtime quirk seen from opposite ends - one throttles the inline
// second cycle, the other does not pace the application at all - and VDXR,
// which blocks a full period and gets this right for free, is deliberately
// left alone rather than being told apart by a measurement that a merely
// late application can also produce.
[[nodiscard]] bool runtime_wait_lacks_pacing(
    const std::shared_ptr<SessionState>& state) noexcept {
    // Enough waits to rule out an application that was simply late for one.
    constexpr std::uint32_t kUnpacedWaitPromotionStreak = 3;
    if (!state->dispatch->steamvr_runtime) {
        return false;
    }
    std::scoped_lock lock(state->mutex);
    return state->minimum_runtime_display_period > 0 &&
           state->unpaced_wait_streak >= kUnpacedWaitPromotionStreak;
}
// The inline path hands the synthetic to the runtime and then, immediately
// after, the real frame. Nothing in the layer decides how far apart those two
// land: the gap is whatever the runtime imposes when it blocks the second
// wait. When that gap is much shorter than a display period both frames
// arrive inside one scanout window, the compositor keeps the later one - the
// real frame - and drops the synthetic. The next window has nothing new and
// repeats. Half the layer's work is discarded, the overlay still counts it,
// and the application is separately halved because each of its frames now
// costs two runtime cycles. A game that held the full rate without the layer
// drops to half with it.
//
// The presenter fixes this by construction: it sleeps to its own
// scanout-locked grid between hand-overs, so the two frames are a period
// apart whatever the runtime does with a wait.
//
// Measured here rather than inferred. The two existing detectors ask whether
// the situation looks like one that needs a presenter - how many threads the
// application uses, how long a wait took - and on Atomic Heart both answer
// no while the output is plainly wrong. Captured on that title across two
// runtimes and two refresh rates, the gap sits at 0.42, 0.45 and 0.54 of a
// period against about 1.0 when the spacing is right, so three quarters
// separates them with margin either way.
//
// A long streak because promoting is a large switch - it hands every
// downstream frame call to another thread, and an over-eager version of the
// SteamVR detector once hung the GPU four milliseconds after firing. Thirty
// pairs is a quarter of a second at 120 Hz and cannot be reached by a hitch,
// while the real thing holds for thousands of consecutive frames.
[[nodiscard]] bool inline_pair_lands_in_one_scanout(
    const std::shared_ptr<SessionState>& state,
    std::chrono::steady_clock::duration gap) noexcept {
    constexpr std::uint32_t kBunchedPairPromotionStreak = 30;
    constexpr std::int64_t kBunchedNumerator = 3;
    constexpr std::int64_t kBunchedDenominator = 4;
    const auto gap_nanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(gap).count();
    std::scoped_lock lock(state->mutex);
    const XrDuration period = state->minimum_runtime_display_period;
    if (period <= 0 || gap_nanoseconds < 0) {
        state->bunched_pair_streak = 0;
        return false;
    }
    const bool bunched =
        gap_nanoseconds * kBunchedDenominator < period * kBunchedNumerator;
    state->bunched_pair_streak =
        bunched ? state->bunched_pair_streak + 1 : 0;
    if (!bunched ||
        state->bunched_pair_streak < kBunchedPairPromotionStreak) {
        return false;
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::presenter_transition,
        static_cast<std::int64_t>(state->bunched_pair_streak),
        static_cast<std::uint64_t>(gap_nanoseconds),
        static_cast<std::uint64_t>(period),
        200);
    return true;
}

[[nodiscard]] bool steamvr_wait_requires_continuous_presenter(
    const std::shared_ptr<SessionState>& state,
    const InternalCycleResult& cycle) noexcept {
    if (!state->dispatch->steamvr_runtime || !cycle.completed) {
        return false;
    }
    const auto elapsed_nanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            cycle.wait_elapsed).count();
    std::uint32_t streak = 0;
    XrDuration baseline = 0;
    bool throttled = false;
    {
        std::scoped_lock lock(state->mutex);
        baseline = state->minimum_runtime_display_period;
        if (baseline > 0) {
            // Only a wait that actually blocked is evidence that the runtime is
            // throttling the inline cycle. An inflated predictedDisplayPeriod
            // says something different: SteamVR widens it when it considers the
            // *caller* late, so counting it closed a feedback loop: a warm-up
            // hitch widened the period, the widened period promoted the
            // presenter, and the promotion hitched harder. UEVR reached the
            // promotion three frames after its first synthesis on two 20 us
            // waits, with SteamVR reporting 33.3 ms and then 22.2 ms against an
            // 11.1 ms baseline, and the GPU hung 4 ms later.
            const XrDuration half_period = baseline / 2;
            throttled = elapsed_nanoseconds >= half_period;
        }
        state->steamvr_throttled_wait_streak = throttled
            ? state->steamvr_throttled_wait_streak + 1
            : 0;
        streak = state->steamvr_throttled_wait_streak;
    }
    if (throttled) {
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            streak,
            elapsed_nanoseconds > 0
                ? static_cast<std::uint64_t>(elapsed_nanoseconds)
                : 0,
            static_cast<std::uint64_t>(cycle.predicted_display_period),
            static_cast<std::uint64_t>(baseline));
    }
    return streak >= 3;
}

void consume_application_frame(
    const std::shared_ptr<SessionState>& state,
    XrTime display_time,
    bool consume_in_submission_order) {
    std::scoped_lock lock(state->mutex);
    if (consume_in_submission_order) {
        if (!state->pending_frames.empty()) {
            state->pending_frames.pop_front();
        }
        return;
    }
    if (state->pending_frames.size() == 1) {
        state->pending_frames.pop_front();
        return;
    }
    const auto frame = std::find_if(
        state->pending_frames.begin(),
        state->pending_frames.end(),
        [display_time](const PendingApplicationFrame& candidate) {
            return candidate.display_time == display_time;
        });
    if (frame == state->pending_frames.end()) {
        return;
    }
    state->pending_frames.erase(state->pending_frames.begin(), std::next(frame));
}

// Called with frame ownership and presenter content excluded. No GUI thread
// touches GPU objects; no new captures may enter during this transaction.
void apply_embedded_control(const std::shared_ptr<SessionState>& state) {
    const auto control = xrfg::embedded::snapshot();
    if (state->control_revision == control.revision) return;
    state->menu_enabled = false;
    {
        std::scoped_lock lock(state->presenter_mutex);
        state->presenter_last_frame.reset();
        state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
    }
    auto swapchains = find_swapchains(state);
    std::vector<std::unique_lock<std::mutex>> capture_locks;
    for (const auto& chain : swapchains) capture_locks.emplace_back(chain->call_mutex);
    std::scoped_lock gpu_lock(state->gpu_mutex);
    HRESULT result = S_OK;
    auto backend = static_cast<xrfg::D3D12OpticalFlowBackend>(control.desired.backend);
    if (backend == xrfg::D3D12OpticalFlowBackend::nvidia &&
        state->nvidia_backend_unavailable) {
        backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
    }
    const xrfg::D3D12NvidiaOpticalFlowOptions options{
        static_cast<xrfg::D3D12NvidiaPerformancePreset>(control.desired.preset),
        static_cast<xrfg::D3D12NvidiaInputScale>(control.desired.scale), control.desired.backward,
        // DCS Control (0030): the session's; DCS Control (0066): or the ini's,
        // once taken in live (a shader flag only: the rebuild below takes it).
        control.occlusion_aware >= 0 ? static_cast<std::uint32_t>(control.occlusion_aware)
                                     : state->nvidia_options.occlusion_aware,
        state->nvidia_options.cockpit_mask, // DCS Control (0031): the session's
        state->nvidia_options.cockpit_parallax_limit_pixels, // DCS Control (0034): the session's
        state->nvidia_options.cockpit_depth, // DCS Control (0035): the session's
        state->nvidia_options.dcs_motion, // DCS Control (0036): the session's
        state->nvidia_options.hud_symbology}; // DCS Control (0049): the session's
    const bool changed = state->control_reconfigure_required || backend != state->optical_flow_backend ||
        options.preset != state->nvidia_options.preset ||
        options.input_scale != state->nvidia_options.input_scale ||
        options.bidirectional != state->nvidia_options.bidirectional ||
        options.occlusion_aware != state->nvidia_options.occlusion_aware; // DCS Control (0066)
    // Enumeration is excluded by frame_call_mutex, so newly created contexts
    // also see this tuple. A partial failure remains bypass, never mixed flow.
    state->optical_flow_backend = backend;
    state->nvidia_options = options;
    state->dlss_motion_vectors = control.desired.motion_vectors == 1;
    // DCS Control (0042): a session that started with generation off made no
    // D3D12 device (0019), and making one under a running game is too risky:
    // an enable is refused (the panel and log say a restart is needed)
    // rather than reported applied while nothing generates.
    const bool restart_needed = control.desired.enabled && !state->d3d12_device;
    state->generation_restart_needed = restart_needed;
    if (restart_needed) {
        result = E_ILLEGAL_STATE_CHANGE;
    }
    const decltype(swapchains) none;
    for (const auto& chain : restart_needed ? none : swapchains) {
        // DCS Control (0050): an arming thread's work is dropped; this arms
        // below with the new configuration, as before.
        retire_async_arm(chain);
        std::unique_lock lock(chain->mutex);
        // The same gates the enumeration path applies, and for the same reason.
        //
        // This loop used to build generation for every colour swapchain in the
        // session. That is what 023bed4 removed from xrEnumerateSwapchainImages:
        // two private swapchains for everything judged eligible spent the
        // runtime's whole swapchain budget on UI quads, mirrors and per-pass
        // targets that never carry a projection view, and The Callisto Protocol
        // under UEVR hit the ceiling hard enough that xrCreateSession returned
        // XR_ERROR_LIMIT_REACHED four times and the game did not reach VR at
        // all. The fix went into the enumeration path; this one was missed, so
        // the same allocation still happened on any control revision - arming,
        // disarming, or changing a setting while a session is live. It only
        // stayed hidden because arming before launch leaves nothing here to
        // iterate.
        //
        // generation_eligible_pending is the projection-use gate: set at
        // enumeration, cleared once a projection layer has actually used the
        // swapchain. generation_declined means creation already failed for this
        // one, and retrying it on every settings change is how a transient
        // refusal becomes a permanent budget leak. The budget flag latches when
        // a runtime refuses a private swapchain, which says something about the
        // whole session rather than this swapchain.
        const bool eligible = chain->generation_eligible_pending &&
            !chain->generation_declined &&
            !state->generation_budget_exhausted.load(std::memory_order_acquire);
        if (!chain->frame_generation && control.desired.enabled && eligible) {
            std::vector<ID3D11Texture2D*> sources;
            for (const auto& image : chain->enumerated_d3d11_images) sources.push_back(image.Get());
            const std::vector<VkImage> vulkan_sources = chain->enumerated_vulkan_images;
            lock.unlock();
            SwapchainEligibilityReason reason{};
            std::uint64_t detail{};
            std::shared_ptr<FrameGenerationSwapchainState> candidate;
            if (state->graphics_binding == SessionGraphicsBinding::d3d11) {
                candidate = create_d3d11_frame_generation_swapchains(chain, sources, &reason, &detail);
            } else if (state->graphics_binding == SessionGraphicsBinding::vulkan) {
                candidate = create_vulkan_frame_generation_swapchains(
                    chain, std::span<const VkImage>(vulkan_sources), &reason, &detail);
            } else {
                candidate = create_d3d12_frame_generation_swapchains(chain, &reason, &detail);
            }
            lock.lock();
            const std::uint64_t auxiliary =
                (static_cast<std::uint64_t>(chain->enumerated_image_count) << 32) |
                chain->create_info.arraySize;
            if (candidate) {
                chain->frame_generation = std::move(candidate);
                chain->generation_eligible_pending = false;
                lock.unlock();
                // Logged, unlike before. Its silence is why a build armed this
                // way showed no eligibility record at all and the two creation
                // paths could not be told apart in a capture.
                log_swapchain_eligibility(
                    chain,
                    SwapchainEligibilityReason::ready,
                    chain->enumerated_image_count,
                    auxiliary);
                lock.lock();
            } else {
                chain->generation_declined = true;
                if (reason == SwapchainEligibilityReason::synthesis_initialize_failed)
                    result = static_cast<HRESULT>(detail);
                lock.unlock();
                log_swapchain_eligibility(chain, reason, detail, auxiliary);
                lock.lock();
            }
        }
        if (chain->frame_generation && chain->frame_generation->synthesizer) {
            auto& synthesis = chain->frame_generation->synthesizer;
            result = synthesis->wait_for_idle();
            if (SUCCEEDED(result) && changed) {
                result = synthesis->reconfigure(backend, options);
                if (FAILED(result) &&
                    backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
                    // The menu switched to NVIDIA on a machine without it.
                    // Same fallback as at creation, and the tray is told the
                    // change applied: generation carries on, on FidelityFX.
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::synthesis_initialize,
                        result,
                        handle_value(state->handle),
                        2,
                        optical_flow_configuration_code(backend, options));
                    state->nvidia_backend_unavailable = true;
                    backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx;
                    result = synthesis->reconfigure(backend, options);
                }
            }
        }
        if (SUCCEEDED(result) && chain->d3d12_history) result = chain->d3d12_history->wait_for_idle();
        if (SUCCEEDED(result) && chain->frame_generation && chain->frame_generation->interop)
            result = chain->frame_generation->interop->wait_for_idle();
        chain->last_released_capture.reset();
        chain->last_released_motion_vectors.reset();
        if (FAILED(result)) break;
    }
    // OptiScaler sees the desired menu value during its earlier DLSS evaluate.
    // A disable stops new publications there. Keep the private snapshot slots
    // alive: the DLSS command list that recorded their CopyResource operations
    // is owned and submitted by the game, so an OFXR fence cannot prove that an
    // open/not-yet-submitted producer list has finished referencing them.
    // Re-enable resets temporal ownership while reusing the retained slots.
    {
        std::scoped_lock lock(state->mutex);
        state->previous_projection.reset();
        state->generation_resume_display_time = 0;
        if (SUCCEEDED(result)) {
            state->optical_flow_backend = backend;
            state->nvidia_options = options;
        }
    }
    state->control_revision = control.revision;
    state->control_reconfigure_required = FAILED(result);
    state->menu_enabled = SUCCEEDED(result) && control.desired.enabled;
    if (state->fps_overlay) state->fps_overlay->reset_metrics();
    xrfg::embedded::applied(state->control_id, control.revision, state->menu_enabled, result);
    xrfg::bridge_flight_logger().event(xrfg::BridgeFlightOperation::embedded_configuration,
        result, control.revision, optical_flow_configuration_code(backend, options), state->menu_enabled ? 1 : 0);
}

// A bridged depth swapchain on D3D11BridgePath::depth_private has runtime
// images nothing ever writes, so depth information naming it must not reach
// the runtime. The application's end-frame data is read-only, so the
// projection layers whose views carry such a node are copied with the node
// unlinked; every other layer pointer is forwarded as it came. The storage
// lives for the xrEndFrame call, which is as long as anything downstream
// reads the application's data: an owned frame copies what it keeps, a
// borrowed one is waited for before this call returns.
struct PrivateDepthStrip {
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    std::vector<const XrCompositionLayerBaseHeader*> layers;
    std::deque<ProjectionLayerCopy> projections;
};

[[nodiscard]] bool names_private_depth_swapchain(const void* next) noexcept {
    const auto* header = static_cast<const XrBaseInStructure*>(next);
    if (header == nullptr ||
        header->type != XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
        return false;
    }
    const auto* depth = reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(header);
    const auto swapchain_state = find_swapchain(depth->subImage.swapchain);
    if (!swapchain_state) {
        return false;
    }
    std::scoped_lock lock(swapchain_state->mutex);
    return swapchain_state->bridge &&
           swapchain_state->bridge->path() == xrfg::D3D11BridgePath::depth_private;
}

// Returns the end info to submit: the application's own unless a projection
// view's chain starts with depth information naming a private depth
// swapchain, in which case a copy without those nodes. Only a leading run
// of such nodes is unlinked: the chain's other structures are of types this
// layer does not know the size of, so a node behind one of them stays.
[[nodiscard]] const XrFrameEndInfo* strip_private_depth(
    const SessionState& state,
    const XrFrameEndInfo* end_info,
    PrivateDepthStrip& storage) {
    if (end_info == nullptr || end_info->layers == nullptr ||
        !state.has_private_depth_swapchain.load(std::memory_order_acquire)) {
        return end_info;
    }
    bool any = false;
    for (std::uint32_t layer_index = 0; layer_index < end_info->layerCount && !any; ++layer_index) {
        const auto* layer = end_info->layers[layer_index];
        if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            continue;
        }
        const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        for (std::uint32_t view_index = 0;
             projection->views != nullptr && view_index < projection->viewCount; ++view_index) {
            if (names_private_depth_swapchain(projection->views[view_index].next)) {
                any = true;
                break;
            }
        }
    }
    if (!any) {
        return end_info;
    }
    storage.info = *end_info;
    storage.layers.assign(end_info->layers, end_info->layers + end_info->layerCount);
    for (std::uint32_t layer_index = 0; layer_index < end_info->layerCount; ++layer_index) {
        const auto* layer = end_info->layers[layer_index];
        if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            continue;
        }
        const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        if (projection->views == nullptr) {
            continue;
        }
        bool affected = false;
        for (std::uint32_t view_index = 0; view_index < projection->viewCount; ++view_index) {
            affected = affected ||
                names_private_depth_swapchain(projection->views[view_index].next);
        }
        if (!affected) {
            continue;
        }
        ProjectionLayerCopy& copy = storage.projections.emplace_back();
        copy.layer_index = layer_index;
        copy.layer = *projection;
        copy.views.assign(projection->views, projection->views + projection->viewCount);
        for (XrCompositionLayerProjectionView& view : copy.views) {
            while (names_private_depth_swapchain(view.next)) {
                view.next = static_cast<const XrBaseInStructure*>(view.next)->next;
            }
        }
        copy.layer.views = copy.views.data();
        storage.layers[layer_index] =
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(&copy.layer);
    }
    storage.info.layers = storage.layers.data();
    return &storage.info;
}

// The swapchains an application's frame names, for the D3D11 bridge's
// release copies (D3D11BridgeSwapchain::release). Returns false when the
// frame carries anything this layer cannot see every swapchain of - a layer
// type or chained structure it does not know - and the caller then treats
// every swapchain as named, which keeps every copy.
[[nodiscard]] bool collect_named_swapchains(
    const XrFrameEndInfo* end_info,
    std::vector<XrSwapchain>* named) {
    if (end_info == nullptr || end_info->type != XR_TYPE_FRAME_END_INFO ||
        end_info->next != nullptr ||
        (end_info->layerCount != 0 && end_info->layers == nullptr)) {
        return false;
    }
    for (std::uint32_t layer_index = 0; layer_index < end_info->layerCount; ++layer_index) {
        const XrCompositionLayerBaseHeader* const layer = end_info->layers[layer_index];
        if (layer == nullptr) {
            continue;
        }
        if (layer->next != nullptr) {
            return false;
        }
        switch (layer->type) {
            case XR_TYPE_COMPOSITION_LAYER_PROJECTION: {
                const auto* projection =
                    reinterpret_cast<const XrCompositionLayerProjection*>(layer);
                if (projection->viewCount != 0 && projection->views == nullptr) {
                    return false;
                }
                for (std::uint32_t view_index = 0; view_index < projection->viewCount;
                     ++view_index) {
                    const XrCompositionLayerProjectionView& view =
                        projection->views[view_index];
                    named->push_back(view.subImage.swapchain);
                    for (const auto* next = static_cast<const XrBaseInStructure*>(view.next);
                         next != nullptr; next = next->next) {
                        if (next->type != XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
                            return false;
                        }
                        named->push_back(
                            reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(next)
                                ->subImage.swapchain);
                    }
                }
                break;
            }
            case XR_TYPE_COMPOSITION_LAYER_QUAD:
                named->push_back(
                    reinterpret_cast<const XrCompositionLayerQuad*>(layer)->subImage.swapchain);
                break;
            case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR:
                named->push_back(reinterpret_cast<const XrCompositionLayerCylinderKHR*>(layer)
                                     ->subImage.swapchain);
                break;
            case XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR:
                named->push_back(reinterpret_cast<const XrCompositionLayerEquirectKHR*>(layer)
                                     ->subImage.swapchain);
                break;
            case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR:
                named->push_back(reinterpret_cast<const XrCompositionLayerEquirect2KHR*>(layer)
                                     ->subImage.swapchain);
                break;
            case XR_TYPE_COMPOSITION_LAYER_CUBE_KHR:
                named->push_back(
                    reinterpret_cast<const XrCompositionLayerCubeKHR*>(layer)->swapchain);
                break;
            default:
                return false;
        }
    }
    return true;
}

// A bridged D3D11 session: tells every bridged swapchain whether this frame
// names it, before anything of the frame goes downstream. A swapchain that
// had stopped copying and is named again gets its last released image copied
// here, on the session's queue; the release mark that follows puts that copy
// ahead of the binding queue's join for this frame, as a copy at release
// would have been. Called before app_end_frame_release_value is taken.
void note_bridged_submissions(
    const std::shared_ptr<SessionState>& state,
    const XrFrameEndInfo* end_info) noexcept {
    try {
        if (!state->d3d11_bridge) {
            return;
        }
        std::vector<XrSwapchain> named;
        const bool complete = collect_named_swapchains(end_info, &named);
        bool caught_up = false;
        bool restart_continuity = false;
        for (const auto& swapchain_state : find_swapchains(state)) {
            std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
            {
                std::scoped_lock lock(swapchain_state->mutex);
                bridge = swapchain_state->bridge;
            }
            if (!bridge) {
                continue;
            }
            const bool submitted = !complete ||
                std::find(named.begin(), named.end(), swapchain_state->handle) != named.end();
            // DCS VR Control (0004): the bridge's copies are the layer's GPU
            // cost too; see layer_gpu_ns.
            state->layer_gpu_ns.fetch_add(bridge->consume_copy_gpu_nanoseconds());
            const bool copied_before = bridge->copies_on_release();
            const HRESULT result = bridge->frame_ended(submitted);
            const bool copies_now = bridge->copies_on_release();
            if (copies_now && !copied_before) {
                // Back after skipping: its releases were not captured, so a
                // generator that ran on it holds history from before the gap.
                // Start over, as after any break in the sequence: this frame
                // passes through (no capture) or primes, the next pairs.
                std::scoped_lock lock(swapchain_state->mutex);
                restart_continuity = restart_continuity ||
                    swapchain_state->frame_generation != nullptr;
            }
            if (copies_now != copied_before) {
                // 5: the swapchain's release copies stopped (c = 0) or
                // resumed (c = 1).
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    5,
                    handle_value(swapchain_state->handle),
                    0,
                    copies_now ? 1U : 0U);
            }
            if (result == S_FALSE) {
                caught_up = true;
            } else if (FAILED(result)) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    4,
                    handle_value(swapchain_state->handle),
                    0,
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(result)));
            }
        }
        if (caught_up) {
            mark_application_release(state.get());
        }
        if (restart_continuity) {
            clear_generation_continuity(state);
        }
    } catch (...) {
    }
}

// DCS VR Control (0008): the per-frame bridged-swapchain walks below work on
// per-thread scratch lists, so a frame allocates nothing once they have grown
// to the session's size. The bridges are held only for the walk.
struct BridgedSwapchainWalkEntry {
    XrSwapchain handle{XR_NULL_HANDLE};
    std::shared_ptr<xrfg::D3D11BridgeSwapchain> bridge;
    // Set for a lazy swapchain (SwapchainState::lazy).
    std::shared_ptr<SwapchainState> lazy_state;
};

struct BridgedSwapchainScratch {
    std::vector<XrSwapchain> named;
    std::vector<BridgedSwapchainWalkEntry> bridges;
};

class BridgedSwapchainWalk {
public:
    explicit BridgedSwapchainWalk(SessionState& state) : scratch_(storage()) {
        scratch_.named.clear();
        scratch_.bridges.clear();
        std::scoped_lock lock(state.bridged_swapchains_mutex);
        for (const auto& entry : state.bridged_swapchains) {
            auto bridge = entry.bridge.lock();
            if (!bridge) {
                continue;
            }
            // A lazy entry whose state is already gone is on its way out.
            auto lazy_state = entry.lazy_state.lock();
            if (entry.lazy && !lazy_state) {
                continue;
            }
            scratch_.bridges.push_back(BridgedSwapchainWalkEntry{
                entry.handle, std::move(bridge), std::move(lazy_state)});
        }
    }
    ~BridgedSwapchainWalk() {
        scratch_.bridges.clear();
        scratch_.named.clear();
    }
    BridgedSwapchainWalk(const BridgedSwapchainWalk&) = delete;
    BridgedSwapchainWalk& operator=(const BridgedSwapchainWalk&) = delete;
    [[nodiscard]] std::vector<XrSwapchain>& named() noexcept { return scratch_.named; }
    [[nodiscard]] const auto& bridges() const noexcept { return scratch_.bridges; }

private:
    static BridgedSwapchainScratch& storage() {
        thread_local BridgedSwapchainScratch scratch;
        return scratch;
    }
    BridgedSwapchainScratch& scratch_;
};

[[nodiscard]] bool has_bridged_copy_swapchains(const SessionState& state) noexcept {
    return state.d3d11_bridge &&
        state.bridged_copy_swapchains.load(std::memory_order_acquire) != 0;
}

// DCS VR Control (0006): while generation rewrites a bridged swapchain's
// frames onto the layer's private swapchains, its releases do not copy into
// the runtime's images (D3D11BridgeSwapchain::set_defer_copies). Before any
// submission that may name such a swapchain directly goes downstream - a
// frame passed through for whatever reason, or a generated frame whose other
// layers name it - the image it released last is copied here, on the
// session's queue, and the release mark is moved past that copy, as 0002's
// catch-up does for a skipped swapchain. `frame` null: every bridged
// swapchain, named or not. `stop_deferring`: and their releases copy again
// from now on. The decision to defer is only ever made after a frame has
// gone to the runtime rewritten (update_bridged_copy_deferral), so a release
// that turns out to belong to a pass-through frame is always caught up here
// before that frame goes down. (DCS Control (0016): moved here from above
// BridgedSwapchainWalkEntry, which it does not describe.)
// `lazy_frame` (DCS VR Control, 0008): the frame whose lazy swapchains are
// caught up (catch_up_lazy) - `frame` when that is given, otherwise the
// application's own frame the caller is about to hand over. Only lazy
// swapchains a known frame names are: one no frame names never costs a
// runtime swapchain, and a frame this layer cannot read names none it can
// translate either (translate_lazy_swapchains).
void catch_up_bridged_copies(
    const std::shared_ptr<SessionState>& state,
    const XrFrameEndInfo* frame,
    bool stop_deferring,
    const XrFrameEndInfo* lazy_frame = nullptr) noexcept {
    try {
        // DCS VR Control (0008): at once without a bridged swapchain that
        // copies (a private depth one never defers and is not listed).
        if (!has_bridged_copy_swapchains(*state)) {
            return;
        }
        BridgedSwapchainWalk walk(*state);
        auto& named = walk.named();
        const bool every = frame == nullptr ||
            !collect_named_swapchains(frame, &named);
        // DCS VR Control (0008): what the lazy swapchains are caught up for.
        bool lazy_known = false;
        std::vector<XrSwapchain> lazy_named_storage;
        const std::vector<XrSwapchain>* lazy_named = &named;
        if (state->lazy_swapchain_count.load(std::memory_order_acquire) != 0) {
            if (frame != nullptr) {
                lazy_known = !every;
            } else if (lazy_frame != nullptr) {
                lazy_known = collect_named_swapchains(lazy_frame, &lazy_named_storage);
                lazy_named = &lazy_named_storage;
            }
        }
        bool copied = false;
        for (const auto& [handle, bridge, lazy_state] : walk.bridges()) {
            if (lazy_state) {
                if (!lazy_known ||
                    std::find(lazy_named->begin(), lazy_named->end(), handle) ==
                        lazy_named->end()) {
                    continue;
                }
                const HRESULT result = catch_up_lazy(*lazy_state, *bridge);
                if (result == S_FALSE) {
                    copied = true;
                } else if (FAILED(result)) {
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::d3d11_bridge,
                        4,
                        handle_value(handle),
                        2,
                        static_cast<std::uint64_t>(static_cast<std::uint32_t>(result)));
                }
                continue;
            }
            if (stop_deferring && bridge->defers_copies()) {
                bridge->set_defer_copies(false);
                // See update_bridged_copy_deferral.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    7,
                    handle_value(handle),
                    0,
                    0);
            }
            if (!every &&
                std::find(named.begin(), named.end(), handle) == named.end()) {
                continue;
            }
            const HRESULT result = bridge->catch_up();
            if (result == S_FALSE) {
                copied = true;
            } else if (FAILED(result)) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    4,
                    handle_value(handle),
                    1,
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(result)));
            }
        }
        if (copied) {
            mark_application_release(state.get());
            std::scoped_lock join_lock(state->binding_join_mutex);
            state->app_end_frame_release_value = state->app_release_counter;
        }
    } catch (...) {
    }
}

// DCS VR Control (0006): after a frame has gone to the runtime, the bridged
// swapchains its releases need not copy for. When the frame went down
// rewritten onto the private swapchains (`output`, what the runtime was
// given), that is every bridged swapchain nothing in it names directly: the
// projection views it was generated from, and the depth the generated frames
// do not carry. When it went down as the application's own (`output` null),
// none. Logged (d3d11_bridge result=7) when a swapchain changes.
void update_bridged_copy_deferral(
    const std::shared_ptr<SessionState>& state,
    const XrFrameEndInfo* output) noexcept {
    try {
        // DCS VR Control (0008): at once without a bridged swapchain that
        // copies. Nothing reaches the runtime's images of a private depth
        // swapchain in any case, and none is listed.
        if (!has_bridged_copy_swapchains(*state)) {
            return;
        }
        BridgedSwapchainWalk walk(*state);
        auto& named = walk.named();
        const bool output_known = output != nullptr &&
            collect_named_swapchains(output, &named);
        for (const auto& [handle, bridge, lazy_state] : walk.bridges()) {
            // DCS VR Control (0008): a lazy swapchain always defers.
            if (lazy_state) {
                continue;
            }
            const bool defer = output_known &&
                std::find(named.begin(), named.end(), handle) == named.end();
            if (defer != bridge->defers_copies()) {
                bridge->set_defer_copies(defer);
                // 7: the swapchain's release copies are deferred (c = 1)
                // or made at release again (c = 0).
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::d3d11_bridge,
                    7,
                    handle_value(handle),
                    0,
                    defer ? 1U : 0U);
            }
        }
    } catch (...) {
    }
}

// DCS VR Control (0008): whether anything the presenter holds - its queue,
// the frame it repeats, the late-frame skip's - names `handle`. A frame this
// layer cannot read counts as naming it.
[[nodiscard]] bool presenter_names_swapchain(SessionState& state, XrSwapchain handle) {
    std::vector<XrSwapchain> named;
    const auto names = [&](const XrFrameEndInfo* info) {
        if (info == nullptr) {
            return false;
        }
        named.clear();
        if (!collect_named_swapchains(info, &named)) {
            return true;
        }
        return std::find(named.begin(), named.end(), handle) != named.end();
    };
    std::scoped_lock lock(state.presenter_mutex);
    if (state.presenter_last_frame && names(&state.presenter_last_frame->info)) {
        return true;
    }
    if (state.presenter_skip_repeat && names(&state.presenter_skip_repeat->info)) {
        return true;
    }
    for (const auto& request : state.presenter_submissions) {
        if (!request) {
            continue;
        }
        if (request->owned_frame && names(&request->owned_frame->info)) {
            return true;
        }
        if (request->borrowed_frame != nullptr && names(request->borrowed_frame)) {
            return true;
        }
    }
    return false;
}

// DCS VR Control (0008): gives back the runtime swapchain of every lazy
// swapchain that no frame has named directly for lazy_runtime_reclaim, that
// nothing the presenter holds names, that no submission in flight pins and
// whose copies have completed. At the top of the application's xrEndFrame,
// before anything of this frame goes down. The frame itself is not asked:
// the application names its swapchain in every frame, and whether the frame
// goes down as its own is decided later; if it does, catch_up_lazy makes the
// runtime swapchain again. Logged as d3d11_bridge result=10.
void reclaim_lazy_runtimes(const std::shared_ptr<SessionState>& state) noexcept {
    try {
        if (state->lazy_swapchain_count.load(std::memory_order_acquire) == 0) {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        BridgedSwapchainWalk walk(*state);
        bool any_due = false;
        for (const auto& entry : walk.bridges()) {
            if (!entry.lazy_state) {
                continue;
            }
            std::scoped_lock lazy_lock(entry.lazy_state->lazy_mutex);
            const auto& lazy = entry.lazy_state->lazy;
            any_due = any_due ||
                (lazy.runtime != XR_NULL_HANDLE && lazy.pins == 0 &&
                 now - lazy.last_used >= state->lazy_runtime_reclaim);
        }
        if (!any_due) {
            return;
        }
        for (const auto& [handle, bridge, lazy_state] : walk.bridges()) {
            if (!lazy_state || presenter_names_swapchain(*state, handle)) {
                continue;
            }
            XrSwapchain runtime = XR_NULL_HANDLE;
            std::int64_t idle_ms = 0;
            {
                std::scoped_lock lazy_lock(lazy_state->lazy_mutex);
                auto& lazy = lazy_state->lazy;
                if (lazy.runtime == XR_NULL_HANDLE || lazy.pins != 0 ||
                    now - lazy.last_used < state->lazy_runtime_reclaim ||
                    !bridge->copies_complete()) {
                    continue;
                }
                runtime = lazy.runtime;
                idle_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - lazy.last_used).count();
                lazy.runtime = XR_NULL_HANDLE;
                lazy.runtime_images.clear();
                lazy.unwaited = false;
            }
            static_cast<void>(state->dispatch->destroy_swapchain(runtime));
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::d3d11_bridge,
                10,
                handle_value(handle),
                handle_value(runtime),
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, idle_ms)));
        }
    } catch (...) {
    }
}

// DCS Control (0032): a move into or out of 1X, as adaptive_switch (the
// reasons are xrfg::latency::AdaptiveReason 8-12): a= the level before, b=
// after, c= the reason's figure. Never under a lock.
void log_cadence_event(const xrfg::latency::CadenceStep& step) noexcept {
    using xrfg::latency::AdaptiveReason;
    using xrfg::latency::CadenceEvent;
    AdaptiveReason reason = AdaptiveReason::none;
    std::uint64_t figure = 0;
    const auto us = [](xrfg::latency::Nanoseconds ns) {
        return ns > 0 ? static_cast<std::uint64_t>(ns / 1000) : 0U;
    };
    switch (step.event) {
    case CadenceEvent::one_entered:
        reason = AdaptiveReason::one_entered;
        figure = us(step.predicted_gpu_one);
        break;
    case CadenceEvent::one_left_late:
        reason = AdaptiveReason::one_left_late;
        figure = step.late_episodes;
        break;
    case CadenceEvent::one_left_slow:
        reason = AdaptiveReason::one_left_slow;
        figure = us(step.predicted);
        break;
    case CadenceEvent::one_left_scene:
        reason = AdaptiveReason::one_left_scene;
        break;
    case CadenceEvent::one_left_stopped:
        reason = AdaptiveReason::one_left_stopped;
        break;
    // DCS Control (0079): CadenceConfig::three_accountable.
    case CadenceEvent::three_left_no_gain:
        reason = AdaptiveReason::three_no_gain;
        figure = step.late_episodes;
        break;
    case CadenceEvent::miss_hold_lifted:
        reason = AdaptiveReason::miss_hold_lifted;
        figure = us(step.predicted);
        break;
    default:
        return;
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::adaptive_switch,
        static_cast<std::int64_t>(reason),
        step.previous,
        step.level,
        figure);
}

// DCS Control (0034): the bytes a slot's images take, for the log: four a
// texel (the colour formats a game hands a headset), every layer and image.
[[nodiscard]] std::uint64_t private_slot_bytes(
    const XrSwapchainCreateInfo& info, std::size_t images) noexcept {
    return static_cast<std::uint64_t>(info.width) * info.height *
        std::max<std::uint32_t>(info.arraySize, 1U) * 4ULL * images;
}

// DCS Control (0034): starts making `generation`'s second synthetic slot, on
// a thread of its own, once. The swapchain's call_mutex is held.
void start_second_synthetic(
    const std::shared_ptr<SwapchainState>& swapchain,
    FrameGenerationSwapchainState& generation,
    std::uint64_t reason) noexcept {
    try {
        if (generation.synthetic_slot_count >= kSyntheticSlotCountDeep) {
            return;
        }
        if (!generation.lazy_slot) {
            generation.lazy_slot = std::make_shared<LazySyntheticSlot>();
        }
        const std::shared_ptr<LazySyntheticSlot> slot = generation.lazy_slot;
        std::scoped_lock lock(slot->mutex);
        if (slot->started) {
            return;
        }
        slot->started = true;
        slot->started_at = std::chrono::steady_clock::now();
        const XrSwapchainCreateInfo info = generation.private_info;
        try {
            slot->worker = std::thread([swapchain, slot, info]() noexcept {
                CreatedPrivateSwapchain created;
                XrResult refusal = XR_SUCCESS;
                bool succeeded = false;
                try {
                    succeeded = create_private_swapchain(swapchain, info, &created, &refusal);
                } catch (...) {
                    succeeded = false;
                }
                try {
                    std::scoped_lock done_lock(slot->mutex);
                    slot->created = std::move(created);
                    slot->succeeded = succeeded && slot->created.state.handle != XR_NULL_HANDLE;
                    slot->refusal = refusal;
                    slot->finished_at = std::chrono::steady_clock::now();
                    slot->done = true;
                } catch (...) {
                }
            });
        } catch (...) {
            // No thread: taken as a creation that failed.
            slot->done = true;
            slot->succeeded = false;
            slot->refusal = XR_ERROR_RUNTIME_FAILURE;
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::synthetic_slot, 1,
            handle_value(swapchain->handle), reason, 0);
    } catch (...) {
    }
}

// DCS Control (0034): takes a made second synthetic slot into the ring - the
// synthesizer's destinations, then the ring itself - between two frames, so
// that the next frame may use it. The swapchain's call_mutex is held. True
// once the generation has both slots.
[[nodiscard]] bool adopt_second_synthetic(
    const std::shared_ptr<SwapchainState>& swapchain,
    FrameGenerationSwapchainState& generation) noexcept {
    try {
        if (generation.synthetic_slot_count >= kSyntheticSlotCountDeep) {
            return true;
        }
        const std::shared_ptr<LazySyntheticSlot> slot = generation.lazy_slot;
        if (!slot) {
            return false;
        }
        std::unique_lock lock(slot->mutex);
        if (!slot->done || slot->adopted) {
            return false;
        }
        std::thread worker = std::move(slot->worker);
        lock.unlock();
        // Done: the thread is returning.
        if (worker.joinable()) {
            worker.join();
        }
        lock.lock();
        const std::shared_ptr<SessionState> session = swapchain->session;
        const auto fail = [&](std::uint64_t detail, std::uint64_t which) {
            if (slot->created.state.handle != XR_NULL_HANDLE && session && session->dispatch &&
                session->dispatch->destroy_swapchain != nullptr) {
                static_cast<void>(session->dispatch->destroy_swapchain(slot->created.state.handle));
            }
            slot->created.state.handle = XR_NULL_HANDLE;
            slot->adopted = true;
            if (session) {
                session->second_synthetic_failed = true;
            }
            if (!slot->failure_logged) {
                slot->failure_logged = true;
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::synthetic_slot, 3,
                    handle_value(swapchain->handle), detail, which);
            }
            return false;
        };
        if (!slot->succeeded || !session) {
            return fail(static_cast<std::uint64_t>(static_cast<std::int64_t>(slot->refusal)), 1);
        }
        const std::vector<ID3D12Resource*>& resources = slot->created.d3d12_resources;
        if (resources.empty() || resources.size() != generation.synthetic_images_per_slot ||
            !generation.synthesizer) {
            return fail(resources.size(), 2);
        }
        HRESULT result = E_FAIL;
        {
            std::scoped_lock gpu_lock(session->gpu_mutex);
            result = generation.synthesizer->add_synthetic_destinations(
                std::span<ID3D12Resource* const>(resources.data(), resources.size()));
        }
        if (FAILED(result)) {
            return fail(static_cast<std::uint32_t>(result), 3);
        }
        generation.synthetic[kSyntheticSlotCountShallow] = slot->created.state;
        slot->created.state.handle = XR_NULL_HANDLE;
        slot->adopted = true;
        generation.synthetic_slot_count = kSyntheticSlotCountDeep;
        const auto took = std::chrono::duration_cast<std::chrono::microseconds>(
            slot->finished_at - slot->started_at);
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::synthetic_slot, 2,
            handle_value(swapchain->handle),
            static_cast<std::uint64_t>(std::max<std::int64_t>(took.count(), 0)),
            private_slot_bytes(generation.private_info, resources.size()));
        return true;
    } catch (...) {
        return false;
    }
}

// DCS Control (0034): whether a frame of three may come - every generation
// of the session has its second synthetic slot, or the session makes none
// lazily. Otherwise each missing one is started (`reason`: see
// BridgeFlightOperation::synthetic_slot) and each made one taken in; false
// until all are in, or for good once one failed. The first call latches
// wanted: a swapchain that arms afterwards makes both slots at once. The
// application's xrEndFrame thread, no swapchain lock held.
[[nodiscard]] bool second_synthetic_ready(
    const std::shared_ptr<SessionState>& state, std::uint64_t reason) noexcept {
    if (!state->lazy_second_synthetic || state->second_synthetic_ready_all.load()) {
        return true;
    }
    if (state->second_synthetic_failed.load()) {
        return false;
    }
    state->second_synthetic_wanted = true;
    bool all = true;
    try {
        for (const auto& swapchain : find_swapchains(state)) {
            std::scoped_lock call_lock(swapchain->call_mutex);
            std::shared_ptr<FrameGenerationSwapchainState> generation;
            {
                std::scoped_lock lock(swapchain->mutex);
                generation = swapchain->frame_generation;
            }
            if (!generation || generation->synthetic_slot_count >= kSyntheticSlotCountDeep) {
                continue;
            }
            start_second_synthetic(swapchain, *generation, reason);
            if (!adopt_second_synthetic(swapchain, *generation)) {
                all = false;
            }
        }
    } catch (...) {
        return false;
    }
    if (all && !state->second_synthetic_failed.load()) {
        state->second_synthetic_ready_all = true;
        return true;
    }
    return false;
}

// DCS Control (0032): a cadence step's level put in force - the next
// xrWaitFrame takes it as its frame's cadence - with its records. The
// display time the application is told needs no rebase for it: it follows
// what is queued, whatever the level (see SessionState::cadence_told_base).
// The xrEndFrame thread, no lock held.
void apply_cadence_step(
    SessionState& state, const xrfg::latency::CadenceStep& step) noexcept {
    state.cadence_hold = step.level;
    if (step.level != step.previous) {
        ++state.cadence_changes_second;
    }
    // DCS Control (0074): 1X left: the frames of 2 (and 3) that follow may
    // take the told-time move the transition needs past their level's hold
    // (xrfg::latency::CadenceTimeResync::left_one) - whatever the cadence
    // preference, steady included, on purpose: a 1X exit leaves the same
    // offset behind under each. A scene change resets
    // the resync itself.
    if (step.previous == 1 && step.level != 1) {
        try {
            std::scoped_lock lock(state.presenter_mutex);
            state.cadence_resync.left_one(
                static_cast<xrfg::latency::Nanoseconds>(state.last_virtual_display_time));
        } catch (...) {
        }
    }
    log_cadence_event(step);
}

// DCS Control (0045): apply_scene_change's adaptive part, once per gap (see
// xrfg::latency::SceneReset): the controllers start over, the cadence steps,
// and the presenter's part is made pending with the gap and what adaptive
// control was doing. DCS Control (0042): before the content lock, which
// needs none of it, so a lock that runs out cannot leave them deciding on
// the old scene's samples.
void restart_scene_controllers(
    const std::shared_ptr<SessionState>& state, std::int64_t gap) {
    // First: an exception below still leaves the presenter's part to do.
    state->scene_reset.begin(gap);
    state->scene_reset_was_probing = false;
    const auto now_ns = steady_nanoseconds(std::chrono::steady_clock::now());
    bool was_probing = false;
    // DCS Control (0032): adaptive cadence leaves 1X at once and starts
    // over from 2.
    std::optional<xrfg::latency::CadenceStep> cadence_step;
    // DCS Control (0034): the stall is the moment to make the ring's
    // second synthetic slot (made lazily) unseen, when 3X looks near:
    // the scene before it worked, at its p90, past the 3X -> 2X headroom
    // bound of two periods (the band a heavier new scene crosses into 3X
    // from).
    bool heavy_for_two = false;
    if (state->adaptive_active.load() && state->lazy_second_synthetic &&
        !state->second_synthetic_wanted.load() &&
        state->frames_per_application_frame.load() == 2) {
        XrDuration period = 0;
        {
            std::scoped_lock lock(state->presenter_mutex);
            period = state->presenter_display_period;
        }
        std::scoped_lock adaptive_lock(state->adaptive_mutex);
        // The last three seconds before the stall.
        const auto before = state->adaptive_controller.stats(
            now_ns, gap + 3 * xrfg::latency::kSecond);
        heavy_for_two = period > 0 && before.p90 > 0 &&
            static_cast<double>(before.p90) >
                xrfg::latency::AdaptiveConfig{}.downshift_fraction * 2.0 *
                    static_cast<double>(period);
    }
    if (heavy_for_two) {
        static_cast<void>(second_synthetic_ready(state, 3));
    }
    if (state->adaptive_active.load()) {
        std::scoped_lock adaptive_lock(state->adaptive_mutex);
        was_probing = state->adaptive_controller.probing();
        state->adaptive_controller.scene_changed(now_ns);
        state->adaptive_missed_slots = 0;
        state->adaptive_late_leaders = 0;
        if (state->cadence_running.load()) {
            cadence_step = state->cadence_controller.scene_changed(now_ns);
        }
    }
    if (cadence_step) {
        apply_cadence_step(*state, *cadence_step);
    }
    state->scene_reset_was_probing = was_probing;
}

// Follows the tray's "3X Frame Gen" switch while the session runs. Called at
// the top of the application's xrEndFrame, under frame_call_mutex, before
// this frame is prepared.
//
// The two shapes share everything the session owns - two current slots and
// two synthetic ones - so nothing is created or destroyed. What changes is
// how many frames the presenter is given per application frame and the
// depth, and both are read by the presenter and by the application's wait.
// So the queue is drained first: every submission of the old shape has gone
// to the runtime, every private image has been released, and the frame that
// follows primes rather than pairing across the change. The application
// sees its period step between two and three display periods at its next
// wait, and one frame without synthetics.
//
// DCS VR Control: with `[ofxr] adaptive_frame_gen` the same switch is taken
// on the adaptive controller's decision (see
// xrfg::latency::AdaptiveFrameGenController), so an adaptive switch costs
// exactly what a tray switch does. Under adaptive control the ini's
// triple_frame_gen is the mode the session started in; a change of it while
// the session runs is the user choosing a mode, so the session switches to
// it and the controller starts over from there, dwell and all. Turning
// adaptive off live puts the session in the mode the ini names; turning it on
// live starts the controller in the mode the session is in. A switch resets
// the 3X release delay and rebases the display time correction.
// DCS VR Control (0009): a scene change (see xrfg::latency::SceneChange),
// seen by layer_end_frame_impl as a gap of a second or more between the
// application's xrEndFrame calls - a mission load - and handled here, on the
// xrEndFrame thread, before this frame is queued. Every adaptive state starts
// over in the shape the session is in:
//   - 3X's deeper pipeline is armed again: the stall drained the queue, so
//     the slots it had taken are gone, and the display time correction goes
//     back to the shape without them;
//   - the release delay and the late-frame skip start over off;
//   - the display time correction keeps its value but measures again and
//     forgets what other shapes taught it;
//   - adaptive control forgets its samples, missed slots, probe backoff and
//     flap record, decides nothing for the scene's settle, and then decides
//     at once (AdaptiveFrameGenController::scene_changed).
// The mode itself is left as it is: the new scene's own evidence moves it.
// DCS Control (0032): adaptive cadence keeps 2X's shape. It is switched into
// once (from 3X, the way a manual change is) and then decides frame by frame
// (xrfg::latency::CadenceController), with no switch of multiplier; a scene
// change leaves 1X and starts its told time from the presenter again.
void apply_scene_change(const std::shared_ptr<SessionState>& state) noexcept {
    try {
        const std::int64_t new_gap = std::exchange(state->scene_change_gap_ns, -1);
        // DCS Control (0045): the adaptive controllers start over once per
        // gap, at its first attempt, on that attempt's samples; a retry only
        // takes the content lock for the presenter's part (SceneReset).
        if (new_gap >= 0) {
            restart_scene_controllers(state, new_gap);
        }
        if (!state->scene_reset.pending) {
            return;
        }
        const std::int64_t gap = state->scene_reset.gap;
        const bool was_probing = state->scene_reset_was_probing;
        std::uint32_t multiplier = 0;
        std::uint32_t slots_before = 0;
        bool skip_was_on = false;
        bool stall_rearmed = false; // DCS Control (0029)
        xrfg::latency::Nanoseconds correction = 0;
        // DCS Control (0040): bounded. A presenter wedged in the runtime's
        // xrEndFrame holds the content lock: the reset is skipped (the
        // latch has tripped, so nothing is generated meanwhile; the stall
        // re-arms in flight or at the next scene change).
        // DCS Control (0045): and kept for the next frame (0042), which only
        // tries the lock: no wait at all on a retry or while the latch has
        // tripped, so a wedged presenter costs the application's thread
        // nothing per frame.
        bool stalled = false;
        {
            std::scoped_lock lock(state->presenter_mutex);
            stalled = state->generation_stall.stalled;
        }
        std::unique_lock<std::timed_mutex> content_lock(
            state->presenter_content_mutex, std::defer_lock);
        const bool locked = state->scene_reset.zero_wait(stalled)
            ? content_lock.try_lock()
            : lock_presenter_content_bounded(*state, content_lock);
        if (!locked) {
            state->scene_reset.missed();
            return;
        }
        state->scene_reset.done();
        ++state->scene_changes;
        {
            std::scoped_lock lock(state->presenter_mutex);
            multiplier = state->frames_per_application_frame;
            slots_before = state->triple_depth.slots;
            skip_was_on = state->late_skip.active();
            state->triple_depth.arm(state->deep_pipeline, multiplier);
            reset_triple_state_locked(*state);
            const std::size_t shallow_mode = xrfg::latency::display_time_mode(
                multiplier, state->deep_pipeline, 0);
            if (slots_before > 0 &&
                state->display_time_corrector.mode != shallow_mode) {
                static_cast<void>(xrfg::latency::rebase_display_time_for_depth(
                    state->display_time_corrector,
                    shallow_mode,
                    -static_cast<std::int32_t>(slots_before),
                    static_cast<xrfg::latency::Nanoseconds>(
                        state->presenter_display_period)));
            }
            xrfg::latency::restart_display_time_learning(
                state->display_time_corrector);
            correction = state->display_time_corrector.correction;
            // DCS Control (0032): the stall drained the queue; adaptive
            // cadence's told time starts again from the presenter's estimate.
            state->cadence_told_base = 0;
            state->cadence_slip = 0;
            state->cadence_resync.reset(); // DCS Control (0059)
            // DCS Control (0029): and the stall latch is re-armed, the new
            // scene's first frames in its quiet period.
            stall_rearmed = rearm_generation_stall_locked(*state);
        }
        content_lock.unlock(); // DCS Control (0040): where the scope ended
        if (stall_rearmed) {
            log_generation_stall_rearmed(1);
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::scene_change,
            gap / 1'000'000,
            multiplier,
            std::min<std::uint64_t>(slots_before, 0xFFFFU) |
                (skip_was_on ? 1ULL << 16 : 0ULL) |
                (was_probing ? 1ULL << 17 : 0ULL),
            static_cast<std::uint64_t>(std::max<xrfg::latency::Nanoseconds>(
                0, correction / 1000)));
    } catch (...) {
    }
}

void apply_live_frame_multiplier(
    const std::shared_ptr<SessionState>& state,
    bool use_continuous_presenter) noexcept {
    try {
        if (!state->triple_switchable) {
            return;
        }
        // DCS Control (0029): nothing is generated while the stall latch is
        // tripped, and a switch would wait for a presenter that may not
        // drain. Decided again once it is re-armed.
        if (state->generation_stalled.load()) {
            return;
        }
        using xrfg::latency::AdaptiveReason;
        const auto now = std::chrono::steady_clock::now();
        const auto now_ns = steady_nanoseconds(now);
        const std::uint32_t current = state->frames_per_application_frame;
        std::uint32_t target = 0;
        AdaptiveReason reason = AdaptiveReason::none;
        std::int64_t decided_p90_ns = -1;
        // DCS Control (0047): for adaptive_switch's c, bits 32-39.
        std::uint32_t backoff_level = 0;
        xrfg::latency::AdaptiveDecision probe_decision{}; // DCS VR Control (0007)
        bool adaptive = state->adaptive_active.load();
        bool adaptive_toggled = false;
        bool ini_triple = state->adaptive_ini_triple;
        // The ini is rewritten by the tray; a read every quarter second is
        // cheap and nothing here is urgent.
        if (now >= state->triple_poll_at) {
            state->triple_poll_at = now + std::chrono::milliseconds(250);
            ini_triple =
                xrfg::implicit_layer::read_triple_frame_gen(current_layer_directory());
            const bool ini_adaptive =
                xrfg::implicit_layer::read_adaptive_frame_gen(current_layer_directory());
            const std::uint32_t ini_target = ini_triple ? 3U : 2U;
            if (ini_adaptive != adaptive) {
                adaptive = ini_adaptive;
                adaptive_toggled = true;
                state->adaptive_active = adaptive;
                if (adaptive) {
                    {
                        std::scoped_lock adaptive_lock(state->adaptive_mutex);
                        state->adaptive_controller.start(current, now_ns);
                    }
                    state->adaptive_missed_slots = 0;
                    state->adaptive_late_leaders = 0;
                    if (!state->readiness_probe) {
                        state->readiness_probe = std::make_unique<ReadinessProbe>(
                            state->adaptive_mutex, state->adaptive_controller,
                            state->triple_slack_sink);
                    }
                } else {
                    target = ini_target;
                    reason = AdaptiveReason::manual;
                }
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_switch,
                    static_cast<std::int64_t>(AdaptiveReason::enabled),
                    adaptive ? 0U : current,
                    adaptive ? current : 0U,
                    0);
            } else if (!adaptive) {
                target = ini_target;
                reason = AdaptiveReason::manual;
            } else if (ini_triple != state->adaptive_ini_triple) {
                if (state->cadence_configured) {
                    // DCS Control (0032): adaptive cadence keeps 2X's shape
                    // whatever triple_frame_gen says; the value is only taken.
                    state->adaptive_ini_triple = ini_triple;
                } else {
                    target = ini_target;
                    reason = AdaptiveReason::manual;
                }
            }
        }
        XrDuration period = 0;
        {
            std::scoped_lock lock(state->presenter_mutex);
            period = state->presenter_display_period;
        }
        if (period <= 0) {
            std::scoped_lock lock(state->mutex);
            period = state->minimum_runtime_display_period;
        }
        // DCS Control (0032): adaptive cadence runs while adaptive control
        // does, in 2X's shape: started here once the session is in it (from
        // 3X, by a switch below), stopped when adaptive control is.
        const bool cadence_wanted = adaptive && state->cadence_configured;
        if (!cadence_wanted && state->cadence_running.load()) {
            xrfg::latency::CadenceStep step{};
            {
                std::scoped_lock adaptive_lock(state->adaptive_mutex);
                step = state->cadence_controller.stop(now_ns);
            }
            state->cadence_running = false;
            apply_cadence_step(*state, step);
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::adaptive_switch,
                static_cast<std::int64_t>(AdaptiveReason::cadence),
                current,
                0,
                0);
        }
        if (cadence_wanted && !state->cadence_running.load() && target == 0) {
            if (current == 2) {
                {
                    std::scoped_lock adaptive_lock(state->adaptive_mutex);
                    state->cadence_controller.start(now_ns);
                }
                state->cadence_hold = 2;
                state->cadence_running = true;
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_switch,
                    static_cast<std::int64_t>(AdaptiveReason::cadence),
                    0,
                    current,
                    state->cadence_preference); // DCS Control (0070)
            } else {
                target = 2;
                reason = AdaptiveReason::cadence;
            }
        }
        const bool cadence = state->cadence_running.load();
        if (cadence && target == 0) {
            // One decision per application frame; the next xrWaitFrame takes
            // it as its frame's own cadence.
            xrfg::latency::CadenceStep step{};
            // DCS Control (0034): a frame of three only once the ring's
            // second synthetic slot is in (made lazily: see
            // SessionState::lazy_second_synthetic).
            const bool three_ready = !state->lazy_second_synthetic ||
                state->second_synthetic_ready_all.load();
            {
                std::scoped_lock adaptive_lock(state->adaptive_mutex);
                const std::uint32_t missed = state->adaptive_missed_slots.exchange(0);
                if (missed != 0) {
                    state->adaptive_controller.add_late(now_ns, missed);
                    state->cadence_controller.add_late(now_ns, missed);
                }
                state->adaptive_controller.add_late_leaders(
                    now_ns, state->adaptive_late_leaders.exchange(0));
                state->cadence_controller.set_three_allowed(three_ready);
                // DCS Control (0079): at the shallow depth only (the depth
                // can change with the session's shape), and not while
                // 0078's detector is armed: on a runtime that holds
                // xrEndFrame the slots lost at 3 are the lead still finding
                // its value, and 2 is where the lead cannot cure them. A
                // live flight (Pimax native, 2026-11-15): 3 left for 2 four
                // seconds after the detector armed, the lead's raises taken
                // back five times at 2, 26.7 frames a second with a slot
                // lost on every frame, where 0078 alone held a clean 30.
                // Turned off, a hold on missed slots in force is dropped.
                state->cadence_controller.set_three_accountable(
                    state->cadence_accountable_enabled && !state->deep_pipeline &&
                    !state->leader_lead_armed.load(std::memory_order_relaxed));
                step = state->cadence_controller.decide(
                    now_ns, static_cast<xrfg::latency::Nanoseconds>(period));
            }
            if (step.three_held) {
                // Started (once), and taken in once made: the next decision
                // may then be three.
                static_cast<void>(second_synthetic_ready(state, 2));
                if (!state->second_synthetic_hold_logged) {
                    state->second_synthetic_hold_logged = true;
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::synthetic_slot, 4, 0, 3,
                        state->second_synthetic_failed.load() ? 1U : 0U);
                }
            } else if (step.level == 3) {
                state->second_synthetic_hold_logged = false;
            }
            apply_cadence_step(*state, step);
            // adaptive_throughput result=6, once a second; see
            // bridge_flight_logger.hpp.
            if (period > 0 && now >= state->cadence_status_at) {
                const bool first = state->cadence_status_at ==
                    std::chrono::steady_clock::time_point{};
                state->cadence_status_at = now + std::chrono::seconds(1);
                const auto& frames = state->cadence_frames_second;
                const auto field = [](std::uint64_t value) {
                    return std::min<std::uint64_t>(value, 0xFFFFU);
                };
                const auto us = [](xrfg::latency::Nanoseconds ns) {
                    return ns > 0
                        ? std::min<std::uint64_t>(
                              static_cast<std::uint64_t>(ns / 1000), 0xFFFFFFFFULL)
                        : 0U;
                };
                const auto seconds = [](xrfg::latency::Nanoseconds ns) {
                    return ns > 0 ? static_cast<std::uint64_t>(
                                        ns / xrfg::latency::kSecond)
                                  : 0U;
                };
                if (!first) {
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::adaptive_throughput,
                        6,
                        field(frames[1]) | (field(frames[2]) << 16) |
                            (field(frames[3]) << 32) | (field(frames[0]) << 48),
                        us(step.predicted) | (us(step.predicted_gpu_one) << 32),
                        field(state->cadence_changes_second) |
                            (field(seconds(step.backoff)) << 16) |
                            (field(seconds(step.one_allowed_at - now_ns)) << 32) |
                            (field(state->cadence_missed_second.exchange(0)) << 48));
                } else {
                    state->cadence_missed_second = 0;
                }
                // DCS Control (0067): the second's prevailing cadence, for
                // the panel (ties to the higher; none when no frame ended).
                {
                    std::uint32_t shown = 0, most = 0;
                    for (std::uint32_t level = 1; level <= 3; ++level) {
                        if (frames[level] != 0 && frames[level] >= most) {
                            most = frames[level];
                            shown = level;
                        }
                    }
                    if (shown != 0) state->cadence_shown = shown;
                }
                state->cadence_frames_second = {};
                state->cadence_changes_second = 0;
            }
        }
        if (adaptive && target == 0 && !cadence) {
            std::scoped_lock adaptive_lock(state->adaptive_mutex);
            const std::uint32_t missed = state->adaptive_missed_slots.exchange(0);
            if (missed != 0) {
                state->adaptive_controller.add_late(now_ns, missed);
            }
            // DCS VR Control (0006): shown, not judged.
            state->adaptive_controller.add_late_leaders(
                now_ns, state->adaptive_late_leaders.exchange(0));
            const auto decision = state->adaptive_controller.evaluate(
                now_ns, static_cast<xrfg::latency::Nanoseconds>(period));
            // DCS VR Control (0007): a probe's events that move nothing are
            // acted on here; the ones that switch, below with the switch.
            if (decision.probe == xrfg::latency::AdaptiveProbeEvent::kept) {
                state->adaptive_controller.probe_kept(now_ns);
            } else if (decision.probe == xrfg::latency::AdaptiveProbeEvent::skipped) {
                state->adaptive_controller.probe_skipped(now_ns);
            }
            probe_decision = decision;
            if (decision.target != 0 && decision.target != current) {
                target = decision.target;
                reason = decision.reason;
                decided_p90_ns = decision.stats.p90;
            }
        }
        // DCS VR Control (0007): adaptive_probe; see bridge_flight_logger.hpp.
        // Recorded outside adaptive_mutex.
        if (probe_decision.probe != xrfg::latency::AdaptiveProbeEvent::none) {
            const auto us = [](std::int64_t ns) {
                return ns > 0 ? static_cast<std::uint64_t>(ns / 1000) : 0U;
            };
            const auto permille = [](double load) {
                return load > 0.0 ? static_cast<std::uint64_t>(load * 1000.0 + 0.5) : 0U;
            };
            const auto ms = static_cast<std::uint64_t>(
                std::max<std::int64_t>(0, probe_decision.probe_interval / 1'000'000));
            switch (probe_decision.probe) {
            case xrfg::latency::AdaptiveProbeEvent::started:
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_probe, 1,
                    us(probe_decision.stats.p50),
                    permille(probe_decision.projected_gpu_load), ms);
                break;
            case xrfg::latency::AdaptiveProbeEvent::kept:
            case xrfg::latency::AdaptiveProbeEvent::failed:
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_probe,
                    probe_decision.probe == xrfg::latency::AdaptiveProbeEvent::kept ? 2 : 3,
                    probe_decision.probe_late,
                    us(probe_decision.stats.p90), ms);
                break;
            case xrfg::latency::AdaptiveProbeEvent::skipped:
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_probe, 4,
                    us(probe_decision.stats.p50),
                    permille(probe_decision.projected_gpu_load), ms);
                break;
            default:
                break;
            }
        }
        // Once a second while the presenter runs: what the controls see.
        if (period > 0 && now >= state->latency_status_at &&
            (adaptive || state->display_time_correction_enabled)) {
            state->latency_status_at = now + std::chrono::seconds(1);
            xrfg::latency::AdaptiveStats stats{};
            if (adaptive) {
                std::scoped_lock adaptive_lock(state->adaptive_mutex);
                stats = state->adaptive_controller.stats(
                    now_ns, xrfg::latency::kSecond);
            }
            xrfg::latency::Nanoseconds correction = 0;
            {
                std::scoped_lock lock(state->presenter_mutex);
                correction = state->display_time_correction_enabled
                    ? state->display_time_corrector.correction
                    : 0;
            }
            // DCS Control (0032): at adaptive cadence's 1X the multiplier
            // is 1 (result 11).
            const std::uint32_t shown_multiplier =
                cadence && state->cadence_hold.load() == 1 ? 1U : current;
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::latency_status,
                static_cast<std::int64_t>(shown_multiplier) + (adaptive ? 10 : 0),
                stats.p90 > 0 ? static_cast<std::uint64_t>(stats.p90 / 1000) : 0U,
                std::min<std::uint64_t>(stats.samples, 0xFFFFU) |
                    (std::min<std::uint64_t>(stats.late, 0xFFFFU) << 16) |
                    // DCS VR Control (0006): late first synthetics (3X).
                    (std::min<std::uint64_t>(stats.late_leaders, 0xFFFFU) << 32),
                static_cast<std::uint64_t>(correction / 1000));
            // DCS VR Control (0004): what the judged value is made of.
            if (adaptive) {
                const auto us = [](std::int64_t ns) {
                    return ns > 0 ? static_cast<std::uint64_t>(ns / 1000) : 0U;
                };
                const auto parts = throughput_part_p90s(
                    state->throughput, now_ns, xrfg::latency::kSecond);
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_throughput,
                    1,
                    us(stats.cpu_p90),
                    us(stats.gpu_p90),
                    static_cast<std::uint64_t>(stats.limiter) +
                        10U * state->throughput.judged_gpu_source);
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_throughput,
                    2,
                    us(parts.app),
                    us(parts.layer),
                    us(stats.latency_p90));
                // DCS VR Control (0006): the optical-flow engine waits per
                // application frame, which result=2's layer figure leaves out,
                // and the late first synthetics of the second.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_throughput,
                    3,
                    us(parts.optical_flow),
                    stats.late_leaders,
                    0);
                // DCS VR Control (0007): the 0004 figures beside the
                // corrected ones, and the GPU's load.
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_throughput,
                    4,
                    us(parts.cpu_old),
                    us(parts.gpu_old),
                    us(parts.other_blocked));
                const auto permille = [](double load) {
                    return load > 0.0
                        ? static_cast<std::uint64_t>(load * 1000.0 + 0.5)
                        : 0U;
                };
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_throughput,
                    5,
                    permille(state->throughput.process_load),
                    permille(state->throughput.adapter_load),
                    state->throughput.adapter_load >= 0.0
                        ? permille(xrfg::latency::projected_gpu_load_at_double_rate(
                              state->throughput.process_load,
                              state->throughput.adapter_load))
                        : 0U);
            }
        }
        // DCS Control (0034): 3X needs the ring's second synthetic slot, made
        // only now if the session makes it lazily. Until it is in, the
        // session stays at 2X: nothing changes and the next decision is
        // taken as this one was (the controller decides the same again, a
        // manual change is seen again).
        if (target == 3 && current != 3) {
            if (!second_synthetic_ready(state, 1)) {
                if (!state->second_synthetic_hold_logged) {
                    state->second_synthetic_hold_logged = true;
                    xrfg::bridge_flight_logger().event(
                        xrfg::BridgeFlightOperation::synthetic_slot, 4, 0, target,
                        state->second_synthetic_failed.load() ? 1U : 0U);
                }
                return;
            }
            state->second_synthetic_hold_logged = false;
        }
        if (target == 0 || target == current) {
            if (reason == AdaptiveReason::manual) {
                if (adaptive && ini_triple != state->adaptive_ini_triple) {
                    // The user picked the mode the session is already in:
                    // the controller starts over from it all the same.
                    std::scoped_lock adaptive_lock(state->adaptive_mutex);
                    state->adaptive_controller.start(current, now_ns);
                }
                state->adaptive_ini_triple = ini_triple;
            }
            return;
        }
        // DCS Control (0029): bounded; a presenter that did not drain in
        // time (XR_TIMEOUT_EXPIRED) is one that did not drain.
        if (use_continuous_presenter &&
            wait_for_presenter_idle(state, true) != XR_SUCCESS) {
            // Nothing changed; the next call decides again (and a manual
            // change is still seen, its ini value not having been taken).
            // DCS VR Control (0008): except a probe, which the controller
            // would start again - and the log record it, above - on every
            // frame until the presenter came back. It is moved on to its
            // next interval instead, recorded as skipped (result=4).
            if (reason == AdaptiveReason::probe && adaptive) {
                {
                    std::scoped_lock adaptive_lock(state->adaptive_mutex);
                    state->adaptive_controller.probe_skipped(now_ns);
                }
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::adaptive_probe, 4,
                    probe_decision.stats.p50 > 0
                        ? static_cast<std::uint64_t>(probe_decision.stats.p50 / 1000)
                        : 0U,
                    0,
                    static_cast<std::uint64_t>(std::max<std::int64_t>(
                        0, probe_decision.probe_interval / 1'000'000)));
            }
            return;
        }
        if (reason == AdaptiveReason::manual) {
            state->adaptive_ini_triple = ini_triple;
        }
        bool deep = false;
        xrfg::latency::Nanoseconds correction_before = 0;
        xrfg::latency::Nanoseconds correction = 0;
        {
            std::scoped_lock content_lock(state->presenter_content_mutex);
            std::scoped_lock lock(state->presenter_mutex);
            state->frames_per_application_frame = target;
            // DCS VR Control (0007): deep_pipeline=1 applies to 3X as well,
            // where the binding allows it.
            state->deep_pipeline = state->deep_pipeline_configured &&
                (target == 2U || state->triple_deep_supported);
            deep = state->deep_pipeline;
            state->triple_depth.arm(deep, target);
            // The release delay belongs to the shape it was found in; slack
            // measured in the old shape is not judged in the new one (0004);
            // the late-frame skip belongs to 3X and to the evidence it was
            // found on, and the queue is empty here (0006).
            reset_triple_state_locked(*state);
            state->presenter_previous_real = false;
            // The display time correction too, scaled to the new period or
            // taken from what was learned in this shape before.
            const auto display_period = static_cast<xrfg::latency::Nanoseconds>(
                state->presenter_display_period > 0
                    ? state->presenter_display_period
                    : period);
            correction_before = state->display_time_corrector.correction;
            correction = xrfg::latency::rebase_display_time_correction(
                state->display_time_corrector,
                xrfg::latency::display_time_mode(target, deep),
                display_period * current,
                display_period * target,
                display_period);
            // The once-per-frame hold counts from here in the new shape.
            state->application_served_serial = state->presenter_frame_serial;
            state->release_rephase_anchor = false; // DCS Control (0079)
            state->application_release_display_time = 0;
            // DCS Control (0032): and adaptive cadence's told time.
            state->cadence_told_base = 0;
            state->cadence_slip = 0;
            state->cadence_resync.reset(); // DCS Control (0059)
        }
        clear_generation_continuity(state);
        if (adaptive) {
            std::scoped_lock adaptive_lock(state->adaptive_mutex);
            // DCS Control (0032): into adaptive cadence's 2X shape, which
            // starts over as a manual choice does - and cadence with it.
            if (reason == AdaptiveReason::cadence && target == 2) {
                state->cadence_controller.start(now_ns);
                state->cadence_hold = 2;
                state->cadence_running = true;
            }
            if (reason == AdaptiveReason::manual ||
                reason == AdaptiveReason::cadence) {
                state->adaptive_controller.start(target, now_ns);
            } else {
                // DCS VR Control (0007): with the reason, so a probe is known.
                state->adaptive_controller.switched(target, now_ns, reason);
            }
            // DCS Control (0047): the back-off level this switch left.
            backoff_level = state->adaptive_controller.backoff_level(now_ns);
            state->adaptive_missed_slots = 0;
            state->adaptive_late_leaders = 0;
        }
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::presenter_transition,
            700,
            target,
            deep ? 1u : 0u,
            2);
        if (adaptive || adaptive_toggled) {
            // DCS Control (0047): c= the p90 (bits 0-31) and the back-off
            // level (32-39).
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::adaptive_switch,
                static_cast<std::int64_t>(reason),
                current,
                target,
                (decided_p90_ns > 0
                     ? std::min<std::uint64_t>(
                           static_cast<std::uint64_t>(decided_p90_ns / 1000), 0xFFFFFFFFULL)
                     : 0U) |
                    (static_cast<std::uint64_t>(std::min<std::uint32_t>(backoff_level, 0xFFU)) << 32));
        }
        if (state->display_time_correction_enabled) {
            // result 0: rebased by a switch rather than measured.
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::display_time_correction,
                0,
                static_cast<std::uint64_t>(correction_before / 1000),
                static_cast<std::uint64_t>(correction / 1000),
                xrfg::latency::display_time_mode(target, deep));
        }
    } catch (...) {
    }
}

// DCS VR Control (0004): the GPU timer for adaptive 2X/3X's evidence, made
// on the xrEndFrame thread the first time it is wanted: on the application's
// D3D11 immediate context (bridged sessions), or on its D3D12 queue. A
// D3D11 interop or Vulkan session has none; its frames are judged on the
// latency fallback.
void create_application_gpu_timer(SessionState& state) noexcept {
    auto& throughput = state.throughput;
    throughput.gpu_timer_tried = true;
    try {
        // Bridged D3D11 only. On the D3D11 interop the runtime works the
        // application's device from the presenter thread as well, and two
        // more users of the immediate context there is not a risk worth a
        // measurement.
        ID3D11Device* d3d11_device = nullptr;
        ID3D11DeviceContext* d3d11_context = nullptr;
        if (state.d3d11_bridge) {
            d3d11_device = state.d3d11_bridge->device.Get();
            d3d11_context = state.d3d11_bridge->context.Get();
        }
        if (d3d11_device != nullptr && d3d11_context != nullptr) {
            auto timer = std::make_unique<xrfg::D3D11FrameGpuTimer>();
            if (SUCCEEDED(timer->initialize(d3d11_device, d3d11_context))) {
                throughput.gpu_timer = std::move(timer);
                throughput.gpu_source = 1;
            }
        } else if (state.graphics_binding == SessionGraphicsBinding::d3d12 &&
                   !state.d3d11_bridge && state.d3d12_device && state.d3d12_queue) {
            auto timer = std::make_unique<xrfg::D3D12QueueFrameGpuTimer>();
            if (SUCCEEDED(timer->initialize(
                    state.d3d12_device.Get(), state.d3d12_queue.Get()))) {
                throughput.gpu_timer = std::move(timer);
                throughput.gpu_source = 2;
            }
        }
    } catch (...) {
    }
}

// DCS VR Control (0007): the GPU statistics sampler (busy time for adaptive
// 2X/3X, memory for `[ofxr] diag_vram`), made on the xrEndFrame thread the
// first time either is wanted, on the adapter the session renders on.
void ensure_gpu_stats(SessionState& state) noexcept {
    const bool busy = state.adaptive_active.load();
    if (state.gpu_stats_tried || (!busy && !state.diag_vram)) {
        return;
    }
    state.gpu_stats_tried = true;
    try {
        LUID adapter{};
        bool found = false;
        if (state.d3d12_device) {
            adapter = state.d3d12_device->GetAdapterLuid();
            found = true;
        } else if (state.d3d11_device) {
            Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
            Microsoft::WRL::ComPtr<IDXGIAdapter> dxgi_adapter;
            DXGI_ADAPTER_DESC description{};
            if (SUCCEEDED(state.d3d11_device.As(&dxgi_device)) &&
                SUCCEEDED(dxgi_device->GetAdapter(dxgi_adapter.GetAddressOf())) &&
                SUCCEEDED(dxgi_adapter->GetDesc(&description))) {
                adapter = description.AdapterLuid;
                found = true;
            }
        }
        if (found) {
            // Busy time is sampled for as long as the session lives once it
            // is wanted: adaptive control can be turned on again.
            state.gpu_stats = std::make_unique<xrfg::GpuStatsSampler>(
                adapter, true, state.diag_vram,
                &state.application_frames_ended);
        }
    } catch (...) {
    }
}

// DCS VR Control (0011): with `[ofxr] diag_vram` the memory the panel shows
// also goes to the flight log once a second (vram_status), so a flight that
// ran short of video memory can be told from one that did not afterwards.
void log_vram_status(SessionState& state) noexcept {
    if (!state.diag_vram || !xrfg::bridge_flight_logger().enabled()) {
        return;
    }
    const std::uint64_t now = GetTickCount64();
    if (now - state.vram_logged_ms < 1000U) {
        return;
    }
    state.vram_logged_ms = now;
    // Only once the session's device is known: ensure_gpu_stats tries once.
    if (state.d3d12_device || state.d3d11_device) {
        ensure_gpu_stats(state);
    }
    if (!state.gpu_stats) {
        return;
    }
    const xrfg::VramStatus vram = state.gpu_stats->snapshot().vram;
    if (!vram.known) {
        return;
    }
    const auto mib = [](std::uint64_t bytes) { return std::min<std::uint64_t>(bytes >> 20U, 0xffffffffU); };
    // Windows gives a process in the background a smaller budget.
    DWORD foreground_process = 0;
    if (HWND foreground = GetForegroundWindow(); foreground != nullptr) {
        GetWindowThreadProcessId(foreground, &foreground_process);
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::vram_status,
        1,
        mib(vram.process_usage) | (mib(vram.budget) << 32U),
        mib(vram.adapter_used) | (mib(vram.adapter_total) << 32U),
        foreground_process == GetCurrentProcessId() ? 1U : 0U);
}

// DCS VR Control (0004): one application frame's throughput evidence, taken
// as its xrEndFrame is entered: the CPU time since the previous one less what
// this thread spent blocked in the layer (ApplicationBlockedScope), and the
// GPU time - the newest completed bracket of the application's own frame
// (xrfg::FrameGpuTimer, closed here) plus the layer's own synthesis and copy
// time averaged per frame. A bracket completes a frame or two after its
// frame; one older than a quarter second is not used, and the frame then has
// no GPU figure. Under adaptive control only; otherwise the bookkeeping is
// just reset.
//
// DCS VR Control (0007): what is judged is corrected on both sides, the old
// figures logged beside it (adaptive_throughput result=4):
//   CPU  the interval less the layer's holds on every application thread
//        that delayed this frame - the xrEndFrame thread's own, and other
//        threads' before this frame's xrBeginFrame (DCS World's wait
//        thread) - as a union; see xrfg::latency::BlockedIntervalLog.
//   GPU  the busy time the OS scheduler measured for this process per
//        application frame (xrfg::GpuStatsSampler), which leaves out the
//        idle the bracket above cannot see; the bracket where no fresh
//        reading exists.
void sample_application_throughput(
    SessionState& state, std::chrono::steady_clock::time_point entered) noexcept {
    auto& throughput = state.throughput;
    if (throughput.gpu_timer) {
        throughput.gpu_timer->close();
    }
    const std::int64_t blocked = std::exchange(t_application_blocked_ns, 0);
    state.application_frames_ended.fetch_add(1, std::memory_order_relaxed);
    ensure_gpu_stats(state);
    if (!state.adaptive_active.load()) {
        throughput.last_entry = {};
        return;
    }
    if (!throughput.gpu_timer_tried) {
        create_application_gpu_timer(state);
    }
    if (throughput.gpu_timer) {
        std::array<std::int64_t, 8> brackets{};
        const std::size_t count = throughput.gpu_timer->collect(brackets);
        if (count != 0) {
            throughput.last_gpu_app_ns = brackets[count - 1];
            throughput.last_gpu_at = entered;
        }
    }
    throughput.layer_ring[throughput.layer_next] = state.layer_gpu_ns.exchange(0);
    throughput.optical_flow_ring[throughput.layer_next] =
        state.layer_optical_flow_ns.exchange(0);
    // DCS Control (0032).
    throughput.synthesis_ring[throughput.layer_next] =
        state.layer_synthesis_gpu_ns.exchange(0);
    throughput.layer_next = (throughput.layer_next + 1) % throughput.layer_ring.size();
    throughput.layer_filled =
        std::min(throughput.layer_filled + 1, throughput.layer_ring.size());
    std::int64_t layer_sum = 0;
    std::int64_t optical_flow_sum = 0;
    std::int64_t synthesis_sum = 0;
    for (std::size_t index = 0; index < throughput.layer_filled; ++index) {
        layer_sum += throughput.layer_ring[index];
        optical_flow_sum += throughput.optical_flow_ring[index];
        synthesis_sum += throughput.synthesis_ring[index];
    }
    const std::int64_t synthesis_per_frame =
        synthesis_sum / static_cast<std::int64_t>(throughput.layer_filled);
    const std::int64_t layer_per_frame =
        layer_sum / static_cast<std::int64_t>(throughput.layer_filled);
    const std::int64_t optical_flow_per_frame =
        optical_flow_sum / static_cast<std::int64_t>(throughput.layer_filled);
    if (throughput.last_entry != std::chrono::steady_clock::time_point{}) {
        const std::int64_t interval = std::chrono::duration_cast<
            std::chrono::nanoseconds>(entered - throughput.last_entry).count();
        const std::int64_t cpu_old = std::max<std::int64_t>(0, interval - blocked);
        // DCS VR Control (0007): every thread's holds that delayed it.
        const auto from = steady_nanoseconds(throughput.last_entry);
        const auto at = steady_nanoseconds(entered);
        const std::int64_t begin_at = state.application_begin_entered_ns.load();
        const std::int64_t other_until =
            begin_at > from && begin_at <= at ? begin_at : from;
        xrfg::latency::BlockedSplit split{};
        try {
            std::scoped_lock lock(g_blocked_mutex);
            split = g_blocked_log.blocked(
                from, at, GetCurrentThreadId(), other_until);
        } catch (...) {
        }
        const std::int64_t cpu = std::max<std::int64_t>(
            0, interval - std::max(split.total, blocked));
        const bool gpu_fresh =
            throughput.last_gpu_app_ns >= 0 &&
            entered - throughput.last_gpu_at < std::chrono::milliseconds(250);
        const std::int64_t gpu_app = gpu_fresh ? throughput.last_gpu_app_ns : -1;
        const std::int64_t gpu_old = gpu_app >= 0 ? gpu_app + layer_per_frame : -1;
        // DCS VR Control (0007): the scheduler's busy time where it is fresh.
        std::int64_t gpu = gpu_old;
        throughput.judged_gpu_source = throughput.gpu_source;
        double projected_load = -1.0;
        if (state.gpu_stats) {
            const auto snapshot = state.gpu_stats->snapshot();
            const auto busy = snapshot.busy;
            if (busy.valid && at - busy.at <= xrfg::latency::kSecond) {
                throughput.process_load = busy.process_load;
                throughput.adapter_load = busy.adapter_load;
                projected_load = xrfg::latency::projected_gpu_load_at_double_rate(
                    busy.process_load, busy.adapter_load);
                if (busy.per_frame >= 0) {
                    gpu = busy.per_frame;
                    throughput.judged_gpu_source = 3;
                }
            }
        }
        try {
            std::scoped_lock adaptive_lock(state.adaptive_mutex);
            state.adaptive_controller.add_frame(at, cpu, gpu);
            if (projected_load >= 0.0) {
                state.adaptive_controller.set_projected_gpu_load(at, projected_load);
            }
            // DCS Control (0032): the same evidence, with synthesis's part.
            if (state.cadence_running.load()) {
                state.cadence_controller.add_frame(at, cpu, gpu, synthesis_per_frame);
            }
        } catch (...) {
        }
        auto& part = throughput.parts[throughput.parts_next];
        part.at = at;
        part.app = gpu_app;
        part.layer = layer_per_frame;
        part.optical_flow = optical_flow_per_frame;
        part.cpu_old = cpu_old;
        part.gpu_old = gpu_old;
        part.other_blocked = std::max<std::int64_t>(0, split.total - split.own);
        throughput.parts_next = (throughput.parts_next + 1) % throughput.parts.size();
    }
    throughput.last_entry = entered;
}

// Opens the next bracket when the application is released, whichever way
// its xrEndFrame returns.
struct ApplicationReleaseMark {
    SessionState* state{};
    ApplicationReleaseMark(const ApplicationReleaseMark&) = delete;
    ApplicationReleaseMark& operator=(const ApplicationReleaseMark&) = delete;
    explicit ApplicationReleaseMark(SessionState* input) : state(input) {}
    ~ApplicationReleaseMark() {
        if (state != nullptr && state->throughput.gpu_timer &&
            state->adaptive_active.load()) {
            state->throughput.gpu_timer->open();
        }
    }
};

XrResult layer_end_frame_impl(
    XrSession session,
    const XrFrameEndInfo* end_info) {
    const auto state = find_session(session);
    if (!state || state->dispatch->end_frame == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }
    // DCS Control (0060): the application's activity, for the 1X deadline
    // (cadence_application_idle_now): inside from here to every return, and
    // the time it entered and returned.
    struct EndFrameActivity {
        SessionState& session;
        static std::int64_t now_ns() noexcept {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        explicit EndFrameActivity(SessionState& entered) noexcept : session(entered) {
            session.application_end_frames_inside.fetch_add(1, std::memory_order_acq_rel);
            session.application_end_activity_ns.store(now_ns(), std::memory_order_release);
        }
        ~EndFrameActivity() {
            session.application_end_activity_ns.store(now_ns(), std::memory_order_release);
            session.application_end_frames_inside.fetch_sub(1, std::memory_order_acq_rel);
        }
        EndFrameActivity(const EndFrameActivity&) = delete;
        EndFrameActivity& operator=(const EndFrameActivity&) = delete;
    } const end_frame_activity(*state);
    // DCS Control (0048): the per-real-frame record, before anything here
    // can hold the frame.
    // Its frame_hold record is written when this call returns, by
    // whichever path.
    std::optional<FrameHoldRecord> frame_hold;
    if (xrfg::bridge_flight_logger().frame_records()) {
        const auto [index, entered] = log_frame_record(*state, end_info);
        frame_hold.emplace(index, entered);
    }
    // DCS VR Control (0009): a gap since the previous xrEndFrame long enough
    // to be a scene change; handled below, before this frame is queued.
    {
        const auto entered = std::chrono::steady_clock::now();
        if (state->scene_last_end_entry != std::chrono::steady_clock::time_point{}) {
            const std::int64_t gap = std::chrono::duration_cast<
                std::chrono::nanoseconds>(entered - state->scene_last_end_entry).count();
            if (xrfg::latency::scene_change_gap(gap)) {
                state->scene_change_gap_ns = gap;
            }
        }
        state->scene_last_end_entry = entered;
    }
    // DCS Control (0043): before any pass-through return below.
    drop_idle_cockpit_mask(*state);
    // DCS VR Control (0004): the frame's throughput evidence, before the
    // layer queues anything of its own on the application's context; and
    // the next frame's GPU bracket opened when this call returns.
    sample_application_throughput(*state, std::chrono::steady_clock::now());
    const ApplicationReleaseMark release_mark(state.get());
    PrivateDepthStrip private_depth_strip;
    end_info = strip_private_depth(*state, end_info, private_depth_strip);

    // Releasable, because the once-per-pair hold at the end of this function
    // must not keep the application's other thread out of xrWaitFrame while it
    // waits. Everything this mutex protects is finished by then.
    std::unique_lock frame_call_lock(state->frame_call_mutex);
    state->application_end_thread_id = GetCurrentThreadId();
    const auto application_end_now = std::chrono::steady_clock::now();
    // Where this frame completed within the presenter's cycle; see
    // application_completion_phase.
    {
        std::scoped_lock pop_lock(state->presenter_mutex);
        if (state->presenter_pop_at !=
                std::chrono::steady_clock::time_point{} &&
            state->presenter_display_period > 0) {
            const auto period = std::chrono::nanoseconds(
                static_cast<std::int64_t>(state->presenter_display_period));
            auto phase = std::chrono::duration_cast<std::chrono::nanoseconds>(
                application_end_now - state->presenter_pop_at);
            if (phase >= std::chrono::nanoseconds::zero()) {
                phase %= period;
                auto& ring = state->application_completion_phase;
                ring[state->application_completion_samples % ring.size()] =
                    phase;
                ++state->application_completion_samples;
            }
        }
    }
    // D3D11 bridge: copies skipped for swapchains no frame named are caught
    // up here if this one names them, before the counter below is taken.
    note_bridged_submissions(state, end_info);
    // DCS VR Control (0008): runtime swapchains of lazy ones no frame has
    // named for a while go back.
    reclaim_lazy_runtimes(state);
    // Every image of the application's that this frame names was released
    // before this call, so the counter as it stands now covers them all.
    {
        std::scoped_lock join_lock(state->binding_join_mutex);
        state->app_end_frame_release_value = state->app_release_counter;
    }
    const bool frame_had_overlapping_wait =
        state->application_frame_has_overlapping_wait;
    const bool pipelined_presenter_mode = state->pipelined_presenter_mode;
    // Both promotions hand the presenter its first frame at the top of an
    // xrEndFrame, before the inline second cycle runs, so the handoff never
    // overlaps a frame this thread has already submitted.
    const bool pipelined_presenter_start_requested =
        state->pipelined_presenter_start_requested ||
        state->steamvr_presenter_start_requested;
    const bool consume_in_submission_order =
        pipelined_presenter_mode || frame_had_overlapping_wait;
    const bool runtime_wait_outstanding = state->runtime_frame_waited_unbegun;
    state->application_frame_in_progress = false;
    state->application_frame_has_overlapping_wait = false;
    if (state->steamvr_delivery &&
        state->application_frames_submitted < kEstablishedApplicationFrames) {
        if (++state->application_frames_submitted >=
            kEstablishedApplicationFrames) {
            state->steamvr_delivery->mark_established();
        }
    }
    if (!frame_had_overlapping_wait && !pipelined_presenter_mode) {
        state->pipelined_wait_streak = 0;
    }
    const bool use_continuous_presenter = continuous_presenter_active(state);
    if (use_continuous_presenter &&
        (end_info == nullptr || end_info->type != XR_TYPE_FRAME_END_INFO)) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    std::unique_lock<std::timed_mutex> presenter_content_lock;
    // Drains the presenter and takes the content lock. Used by the paths that
    // hand the runtime the application's own composition unchanged: they have
    // no private output of their own, so the retained repeat has to be settled
    // before they submit.
    const auto enter_presenter_exclusive = [&]() -> XrResult {
        if (!use_continuous_presenter || presenter_content_lock.owns_lock()) {
            return XR_SUCCESS;
        }
        // DCS Control (0050): timed (slow_step result=3, from 1 ms).
        const auto exclusive_started = std::chrono::steady_clock::now();
        const auto timed = [&](XrResult outcome) {
            log_slow_step(3, exclusive_started, handle_value(state->handle),
                outcome == XR_SUCCESS ? 0U
                    : outcome == XR_TIMEOUT_EXPIRED ? 1U : 2U,
                1);
            return outcome;
        };
        // DCS Control (0029): bounded. XR_TIMEOUT_EXPIRED: the presenter
        // did not drain in time and the stall latch has tripped; the caller
        // takes nothing it would need the content lock for.
        const XrResult idle_result = wait_for_presenter_idle(state, true);
        if (idle_result != XR_SUCCESS) {
            return timed(idle_result);
        }
        // DCS Control (0040): and the content lock, bounded the same way:
        // XR_TIMEOUT_EXPIRED as the drain's.
        if (!lock_presenter_content_bounded(*state, presenter_content_lock)) {
            return timed(XR_TIMEOUT_EXPIRED);
        }
        return timed(XR_SUCCESS);
    };

    apply_scene_change(state); // DCS VR Control (0009)
    apply_live_frame_multiplier(state, use_continuous_presenter);
    apply_embedded_control(state);
    log_vram_status(*state); // DCS VR Control (0011)
    const bool manually_disarmed = state->manual_control.stop_requested();
    if (manually_disarmed && !state->manual_stop_applied) {
        // The existing queue has been drained before taking the content lock.
        // Do not unload hooks/resources, cancel submitted GPU work, or hand
        // overlapping frame calls to a different owner mid-cycle.
        clear_generation_continuity(state);
        {
            std::scoped_lock presenter_lock(state->presenter_mutex);
            state->presenter_last_frame.reset();
            state->presenter_skip_repeat.reset(); // DCS VR Control (0006)
        }
        state->manual_stop_applied = true;
        if (state->fps_overlay) state->fps_overlay->suspend();
    }
    if (state->fps_overlay && !manually_disarmed) {
        // DCS Control (0042): the status is read under the GPU lock and
        // handed to the overlay outside it; only the upload, which queues GPU
        // work, stays under it (the overlay no longer holds its own lock
        // across the runtime's xrEndFrame, so this waits on nothing long).
        std::unique_lock gpu_lock(state->gpu_mutex);
        // DCS VR Control diagnostic panel: what generation is doing now, as
        // apply_embedded_control just left it.
        xrfg::GenerationStatus generation;
        generation.known = true;
        generation.enabled = state->menu_enabled.load();
        generation.nvidia =
            state->optical_flow_backend == xrfg::D3D12OpticalFlowBackend::nvidia;
        generation.nvidia_unavailable = state->nvidia_backend_unavailable;
        generation.budget_exhausted =
            state->generation_budget_exhausted.load(std::memory_order_acquire);
        // DCS Control (0067): under adaptive cadence, what the frames
        // actually used over the last second (1X, 2 or 3).
        const std::uint32_t cadence_shown = state->cadence_running.load()
            ? state->cadence_shown.load() : 0U;
        generation.multiplier = cadence_shown != 0
            ? cadence_shown : state->frames_per_application_frame.load();
        generation.adaptive = state->adaptive_active.load() || state->cadence_running.load();
        generation.restart_needed = state->generation_restart_needed.load();
        // DCS VR Control (0007): `[ofxr] diag_vram`.
        std::optional<xrfg::VramStatus> vram;
        if (state->diag_vram && state->gpu_stats) {
            vram = state->gpu_stats->snapshot().vram;
        }
        gpu_lock.unlock();
        state->fps_overlay->set_generation_status(generation);
        if (vram) {
            state->fps_overlay->set_vram_status(*vram, true);
        }
        gpu_lock.lock();
        state->fps_overlay->application_frame(end_info);
    }

    // DCS Control (0029): the borrowed submission's wait ran out (the frame
    // was taken back out of the queue): the presenter is not to be stopped
    // after it, which would wait for a thread that may be stuck.
    bool borrowed_wait_ran_out = false;
    const auto submit_borrowed_to_presenter = [&]() -> XrResult {
        auto request = enqueue_presenter_submission(state, nullptr, end_info);
        if (presenter_content_lock.owns_lock()) {
            presenter_content_lock.unlock();
        }
        return wait_for_presenter_submission(
            state, request, &borrowed_wait_ran_out);
    };
    const auto start_requested_pipelined_presenter =
        [&](std::shared_ptr<GeneratedFrameEndInfo> seed_frame) -> XrResult {
            if (!pipelined_presenter_start_requested) {
                return XR_SUCCESS;
            }
            // frame_call_mutex is held here, so the wait flag and the frame
            // it names are stable; the presenter takes the frame over.
            std::optional<XrFrameState> adopted_frame_state;
            if (runtime_wait_outstanding &&
                state->last_inline_frame_state_valid) {
                adopted_frame_state = state->last_inline_frame_state;
            }
            if (!start_continuous_presenter(
                    state,
                    std::move(seed_frame),
                    true,
                    adopted_frame_state)) {
                return XR_ERROR_RUNTIME_FAILURE;
            }
            if (adopted_frame_state) {
                state->runtime_frame_waited_unbegun = false;
            }
            state->pipelined_presenter_start_requested = false;
            state->steamvr_presenter_start_requested = false;
            return wait_for_presenter_idle(state, false);
        };
    // DCS Control (0032): under adaptive cadence, the frame's own cadence,
    // fixed at its xrWaitFrame (PendingApplicationFrame::frames): it makes
    // that many submissions less one synthetics, at k / N, and is held that
    // many presenter frames once it is queued. At 1X it is shown unchanged -
    // a prime, its frame alone - and nothing is synthesized. What it queues
    // short of its cadence (a prime, a pass-through, a refusal), the next
    // frame's told time gives back (cadence_slip).
    const std::optional<PendingApplicationFrame> cadence_record =
        use_continuous_presenter && state->cadence_running.load() &&
                end_info != nullptr
        ? latest_pending_application_frame(
              state, end_info->displayTime, consume_in_submission_order)
        : std::nullopt;
    const bool cadence_frame =
        cadence_record && cadence_record->cadence && cadence_record->frames != 0;
    const bool cadence_one = cadence_frame && cadence_record->frames == 1;
    // Its hold; 0 (the multiplier's, as before) for a frame told without one.
    const std::uint32_t cadence_hold_frames =
        cadence_frame ? cadence_record->frames : 0U;
    const auto note_cadence_queued = [&](std::uint32_t queued) {
        if (cadence_frame) {
            state->cadence_slip.fetch_sub(
                static_cast<std::int64_t>(cadence_record->frames) -
                static_cast<std::int64_t>(queued));
        }
    };
    // DCS Control (0040): the drain before a pass-through ran out (for
    // note_stalled_pass_through).
    bool bypass_exclusive_timed_out = false;
    const auto bypass_generation =
        [&](GenerationPrepareReason reason) -> XrResult {
            // DCS Control (0032): nothing of this frame's names a private
            // image (the next one's admission bound under adaptive cadence).
            state->cadence_previous_frames = 0;
            const XrResult exclusive_result = enter_presenter_exclusive();
            if (XR_FAILED(exclusive_result)) {
                return exclusive_result;
            }
            bypass_exclusive_timed_out = exclusive_result == XR_TIMEOUT_EXPIRED;
            // DCS Control (0029): the presenter did not drain within the
            // stall bound. Failing open: this frame is not shown (the
            // runtime keeps showing what it has) and the application goes
            // on, rather than waiting on a presenter that may never come
            // back. Recorded as generation_prepare with c=1.
            if (exclusive_result == XR_TIMEOUT_EXPIRED) {
                xrfg::bridge_flight_logger().event(
                    xrfg::BridgeFlightOperation::generation_prepare,
                    static_cast<std::int64_t>(reason),
                    0,
                    0,
                    1);
                if (end_info != nullptr) {
                    consume_application_frame(
                        state,
                        end_info->displayTime,
                        consume_in_submission_order);
                }
                note_cadence_queued(0); // DCS Control (0032)
                return XR_SUCCESS;
            }
            // DCS VR Control (0006): the application's own composition goes
            // down: whatever a release left uncopied while generation ran is
            // copied first, and releases copy again until it runs again.
            // (0008: and a lazy swapchain it names gets its runtime one.)
            catch_up_bridged_copies(state, nullptr, true, end_info);
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::generation_prepare,
                static_cast<std::int64_t>(reason),
                0,
                0,
                0);
            const auto end_token = xrfg::bridge_flight_logger().begin(
                xrfg::BridgeFlightOperation::downstream_first_end_frame,
                handle_value(session),
                end_info ? static_cast<std::uint64_t>(end_info->displayTime) : 0,
                end_info ? end_info->layerCount : 0);
            if (!use_continuous_presenter) {
                join_runtime_queue_to_application(
                    state.get(), state->app_end_frame_release_value);
            }
            // DCS VR Control (0008): see translate_lazy_swapchains.
            LazyTranslation lazy_translation;
            const XrFrameEndInfo* const downstream = use_continuous_presenter
                ? end_info
                : translate_lazy_swapchains(*state, end_info, lazy_translation);
            const XrResult end_result = use_continuous_presenter
                ? submit_borrowed_to_presenter()
                : with_runtime_entry(state, [&] {
                      return state->fps_overlay
                          ? state->fps_overlay->end_frame(downstream, false)
                          : state->dispatch->end_frame(session, downstream);
                  });
            xrfg::bridge_flight_logger().end(
                end_token,
                xrfg::BridgeFlightOperation::downstream_first_end_frame,
                end_result,
                0,
                0,
                0);
            if (XR_SUCCEEDED(end_result) && end_info != nullptr) {
                consume_application_frame(
                    state,
                    end_info->displayTime,
                    consume_in_submission_order);
            }
            // DCS Control (0032): the application's own frame, alone.
            note_cadence_queued(
                XR_SUCCEEDED(end_result) && !borrowed_wait_ran_out ? 1U : 0U);
            if (XR_SUCCEEDED(end_result) && !use_continuous_presenter) {
                const XrResult start_result =
                    start_requested_pipelined_presenter(nullptr);
                if (XR_FAILED(start_result)) {
                    return start_result;
                }
            }
            if (use_continuous_presenter && !pipelined_presenter_mode &&
                !borrowed_wait_ran_out) {
                stop_continuous_presenter(state);
                std::scoped_lock lock(state->mutex);
                state->steamvr_throttled_wait_streak = 0;
                // Both promotion routes start over, or the demotion would be
                // undone by the next frame that measures the same runtime.
                state->unpaced_wait_streak = 0;
            }
            return end_result;
        };

    // DCS Control (0029): the stall latch has tripped: the frame passes
    // through, as with the tray's off switch. The generation continuity is
    // cleared once per trip, so the first frame after a re-arm primes rather
    // than pairing with one from before the stall.
    // DCS Control (0040): and a frame passed through the presenter counts
    // towards re-arming the latch in flight; `waits_held` false for one whose
    // admission wait already ran out.
    const auto bypass_stalled = [&](bool waits_held = true) -> XrResult {
        const std::uint32_t serial = state->generation_stall_serial.load();
        if (state->generation_stall_cleared != serial) {
            state->generation_stall_cleared = serial;
            clear_generation_continuity(state);
        }
        const auto started = std::chrono::steady_clock::now();
        const XrResult result =
            bypass_generation(GenerationPrepareReason::generation_stalled);
        if (use_continuous_presenter) {
            note_stalled_pass_through(*state,
                std::chrono::steady_clock::now() - started,
                waits_held && XR_SUCCEEDED(result) &&
                    !bypass_exclusive_timed_out && !borrowed_wait_ran_out);
        }
        return result;
    };

    bool generation_cooling_down = false;
    bool structural_quarantine_active = false;
    {
        std::scoped_lock lock(state->mutex);
        if (state->generation_resume_wall_time !=
            std::chrono::steady_clock::time_point{}) {
            if (application_end_now >= state->generation_resume_wall_time) {
                state->generation_resume_wall_time = {};
            } else {
                generation_cooling_down = true;
                structural_quarantine_active = true;
            }
        }
        if (state->generation_resume_display_time != 0) {
            if (end_info != nullptr &&
                end_info->displayTime >= state->generation_resume_display_time) {
                state->generation_resume_display_time = 0;
            } else {
                generation_cooling_down = true;
            }
        }
    }
    if (generation_cooling_down || manually_disarmed || !state->menu_enabled) {
        return bypass_generation(
            manually_disarmed
                ? GenerationPrepareReason::manual_disarmed
                : structural_quarantine_active
                    ? GenerationPrepareReason::structural_quarantine_active
                    : GenerationPrepareReason::cooldown_active);
    }
    if (state->generation_stalled.load()) {
        return bypass_stalled();
    }

    ProjectionSnapshot current_snapshot{};
    const bool has_projection =
        capture_projection_snapshot(end_info, &current_snapshot);
    // DCS Control (0029): the release that started this frame, taken before
    // any hold below moves it on to the next one's.
    if (state->application_released_at != std::chrono::steady_clock::time_point{}) {
        current_snapshot.released_at_ns =
            steady_nanoseconds(state->application_released_at);
    }
    ProjectionMappingResult resource_mappings{};
    if (has_projection) {
        resource_mappings = build_projection_resource_mappings(current_snapshot);
    } else {
        resource_mappings.reason = ProjectionMappingReason::no_projection_views;
    }
    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::projection_mapping,
        static_cast<std::int64_t>(resource_mappings.reason),
        end_info ? static_cast<std::uint64_t>(end_info->displayTime) : 0,
        (static_cast<std::uint64_t>(current_snapshot.layers.size()) << 32) |
            resource_mappings.mappings.size(),
        resource_mappings.detail);
    // The first frame that names a swapchain as a projection view is where the
    // deferred generation resources are taken - but taking them here, between
    // the application's xrEndFrame and the submission that follows it, puts
    // the cost of creating them on the frame's own deadline. Synthesizer
    // initialization measured 80 ms and 46 ms in one captured session, which
    // is seven display periods: the submission left 92 ms after the
    // application entered xrEndFrame, the runtime rejected its display time
    // with XR_ERROR_TIME_INVALID, and the failure quarantined generation for a
    // second. Generation then engaged several seconds into the session instead
    // of immediately.
    //
    // So the frame that triggers arming passes through, and the arming happens
    // after its submission has gone out. It costs one frame at world load
    // rather than a rejected submission and a second of outage, and the next
    // frame generates.
    const std::span<const ProjectionResourceMapping> projection_mappings(
        resource_mappings.mappings.data(),
        resource_mappings.mappings.size());
    const bool generation_arming_pending =
        resource_mappings.ready() &&
        projection_frame_generation_pending(state, projection_mappings);
    if (!resource_mappings.ready() || generation_arming_pending) {
        clear_generation_continuity(state);
        if (!resource_mappings.ready() &&
            resource_mappings.reason !=
                ProjectionMappingReason::no_projection_views) {
            schedule_generation_quarantine(
                state,
                GenerationQuarantineReason::projection_mapping_failed,
                (static_cast<std::uint64_t>(resource_mappings.reason) << 56) |
                    (resource_mappings.detail & 0x00FFFFFFFFFFFFFFULL));
        }
        const XrResult passthrough_result =
            bypass_generation(GenerationPrepareReason::empty_mappings);
        if (!generation_arming_pending) {
            return passthrough_result;
        }
        // The application's frame is already downstream; nothing this costs is
        // on its deadline any more.
        if (!ensure_projection_frame_generation(state, projection_mappings)) {
            // A refusal means the runtime has no swapchains left for the
            // application either. A queued submission names a private
            // swapchain, so the presenter must be idle and its content lock
            // held before one is destroyed.
            const XrResult exclusive_result = enter_presenter_exclusive();
            if (XR_FAILED(exclusive_result)) {
                return exclusive_result;
            }
            // DCS Control (0029): not drained (a stalled presenter): nothing
            // is destroyed under it; the next refusal tries again.
            if (exclusive_result == XR_SUCCESS) {
                release_session_generation_budget(state);
            }
        }
        return passthrough_result;
    }
    // An inline session whose next wait the runtime already holds: the inline
    // second cycle's own wait would block until the held frame is begun,
    // which the render thread can only do after this call returns. DCS World
    // deadlocked there with the presenter's first wait. A session that can
    // take a presenter passes the frame through - a promotion pending at this
    // end still happens, and the presenter begins the held frame. One that
    // never takes a presenter (presenter_forbidden) generates anyway: its
    // cycle adopts the held frame (submit_current_cycle), because for DCS's
    // shape this is every frame, and passing them all through meant no
    // generation at all. After arming, so a session that starts this way
    // still arms on its first frame.
    const bool adopt_outstanding_wait = !use_continuous_presenter &&
        runtime_wait_outstanding && presenter_forbidden(*state) &&
        state->last_inline_frame_state_valid;
    if (!use_continuous_presenter && runtime_wait_outstanding &&
        !adopt_outstanding_wait) {
        clear_generation_continuity(state);
        return bypass_generation(
            GenerationPrepareReason::inline_wait_outstanding);
    }
    const std::optional<XrDuration> application_display_period =
        latest_pending_application_period(
            state,
            current_snapshot.display_time,
            consume_in_submission_order);
    const bool latest_application_frame = application_display_period.has_value();
    std::optional<ProjectionSnapshot> previous_snapshot;
    {
        std::scoped_lock lock(state->mutex);
        previous_snapshot = state->previous_projection;
    }
    const bool snapshots_compatible =
        !previous_snapshot ||
        projection_snapshots_compatible(
            *previous_snapshot,
            current_snapshot,
            !state->deep_pipeline);
    // DCS Control (0032): never at adaptive cadence's 1X.
    const bool metadata_pairable =
        latest_application_frame && previous_snapshot && snapshots_compatible &&
        !cadence_one;
    if (previous_snapshot && !snapshots_compatible) {
        if (!projection_resource_layout_compatible(
                *previous_snapshot,
                current_snapshot)) {
            enter_generation_quarantine(
                state,
                GenerationQuarantineReason::projection_changed,
                static_cast<std::uint64_t>(current_snapshot.display_time));
            return bypass_generation(
                GenerationPrepareReason::structural_quarantine_active);
        }
        // Recenter/reference-space and layer-flag changes are safe to prime
        // immediately; do not turn an ordinary pose-space transition into a
        // one-second outage.
        clear_generation_continuity(state);
    }
    // Admit this frame once the presenter has retired the previous pair's
    // synthetic, leaving only its current submission un-retired.
    //
    // Waiting for the queue to empty instead spent half the available budget:
    // the application was released only after the second of two paced
    // submissions and still had to enqueue before the very next slot, so it
    // had one display period to render a frame that two periods were available
    // for. Admitting it a slot earlier is what the alternating current
    // swapchain exists to make safe -- the previous pair's un-retired current
    // frame names the other slot, and its synthetic has been retired, so
    // neither can be repointed by the release below.
    //
    // The deeper pipeline admits one notch later in the count, because the
    // presenter holds each synthetic a display period longer: at the shallow
    // bound the application would be kept waiting for a slot the pipeline is
    // holding on purpose. That needs the synthetic ring for the same reason
    // the current one exists -- the previous pair's synthetic is no longer
    // retired by the time we release into it.
    // DCS VR Control (0007): 3X's deeper pipeline admits at the shallow
    // bound. Its extra slot sits inside the frame's own three: the
    // application arrives while its previous frame's second synthetic is
    // going out, and by then only that frame's real one is outstanding - so
    // the two synthetic slots are free, as they are shallow.
    // DCS Control (0032): under adaptive cadence the bound follows the
    // frame's own cadence and the previous frame's submissions; see
    // xrfg::latency::cadence_admission_bound.
    if (use_continuous_presenter) {
        const XrResult capacity_result = wait_for_presenter_capacity(
            state,
            cadence_frame
                ? xrfg::latency::cadence_admission_bound(
                      metadata_pairable ? cadence_record->frames : 1U,
                      state->cadence_previous_frames,
                      state->deep_pipeline)
                : state->deep_pipeline && state->frames_per_application_frame <= 2
                ? 2
                : 1);
        if (XR_FAILED(capacity_result)) {
            return capacity_result;
        }
        // DCS Control (0029): the wait ran out: nothing is prepared yet, so
        // the frame passes through.
        // DCS Control (0040): on the wait's own answer, whatever the latch
        // says by now.
        if (capacity_result == XR_TIMEOUT_EXPIRED) {
            return bypass_stalled(false);
        }
        if (state->generation_stalled.load()) {
            return bypass_stalled();
        }
        if (presenter_hold_at_admission(*state) && metadata_pairable) {
            // The once-per-pair hold, ahead of synthesis rather than after the
            // hand-over: see presenter_hold_at_admission for why the placement
            // matters. Only a frame that will pair is held, as it was after
            // the hand-over; a prime costs the presenter one frame, not two.
            // It returns without an error on a presenter failure; the enqueue
            // below is what refuses the frame.
            const bool hold_ran_out =
                wait_for_presenter_pair(state, cadence_hold_frames); // 0032
            // DCS Control (0029): the hold ran out: pass the frame through.
            // DCS Control (0040): on the hold's own answer.
            if (hold_ran_out) {
                return bypass_stalled(false);
            }
            if (state->generation_stalled.load()) {
                return bypass_stalled();
            }
        }
    }
    // The synthetic is displayed one display period before the current frame,
    // so it should show the scene as it was one period before the current
    // capture - which is halfway between the two captures only when they are
    // two display periods apart, that is when the application is running at
    // exactly half the display rate. Away from that the fixed midpoint places
    // the synthetic at the wrong instant, and because the error tracks the
    // application's frame interval it changes every frame rather than being a
    // constant offset nobody would see. Alternating early and late is what
    // reads as judder.
    // DCS Control (0032): the frame's own cadence under adaptive cadence (2
    // or 3; a 1X frame primes and makes none).
    const std::uint32_t frames_per_frame = cadence_frame
        ? std::max<std::uint32_t>(2U, cadence_record->frames)
        : state->frames_per_application_frame.load();
    // DCS Control (0040): the cadence the next frame's release interval
    // follows (its hold): the frame's own, 1 at adaptive cadence's 1X.
    current_snapshot.frames = cadence_frame
        ? std::max<std::uint32_t>(1U, cadence_record->frames)
        : frames_per_frame;
    // DCS VR Control (0006): while the 3X late-frame skip is on, the frame's
    // first synthetic is not made - its slot re-presents the previous real
    // frame - and its one synthetic is the second, at the second's instant.
    // Only for a frame the presenter could re-present in turn: projection
    // layers alone (see skip_repeat_safe). The presenter tells such a frame
    // by skip_led and gives its synthetic the second synthetic's slot.
    const bool skip_led_frame = use_continuous_presenter &&
        frames_per_frame > 2 && metadata_pairable &&
        state->late_skip_active.load() && end_info != nullptr &&
        end_info->layerCount != 0 && end_info->layers != nullptr &&
        std::all_of(
            end_info->layers,
            end_info->layers + end_info->layerCount,
            [](const XrCompositionLayerBaseHeader* layer) {
                return layer != nullptr &&
                    layer->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION;
            });
    const float interpolation_fraction = synthetic_interpolation_fraction(
        state,
        previous_snapshot,
        current_snapshot,
        frames_per_frame,
        skip_led_frame ? 1 : 0,
        cadence_frame); // DCS Control (0032)
    // 3X: the second synthetic, a period after the first and a period before
    // the real frame.
    const std::optional<float> extra_interpolation_fraction =
        frames_per_frame > 2 && !skip_led_frame
            ? std::optional<float>(synthetic_interpolation_fraction(
                  state,
                  previous_snapshot,
                  current_snapshot,
                  frames_per_frame,
                  1,
                  cadence_frame))
            : std::nullopt;
    // DCS Control (0050): this frame's number for the private slot its
    // capture writes (begin_capture_epoch), under `[ofxr]
    // pipelined_deep_hold` on the presenter path; 0 otherwise (its real frame
    // is then never re-presented by the 2X hold).
    // DCS Control (0063): a wait for the re-presented slot that ran out
    // passes the frame through (nothing is prepared yet), as a capacity
    // wait that ran out does.
    bool capture_epoch_pass_through = false;
    const std::uint64_t frame_capture_epoch =
        use_continuous_presenter && state->pipelined_deep_hold
        ? begin_capture_epoch(state, &capture_epoch_pass_through)
        : 0;
    if (capture_epoch_pass_through) {
        return bypass_stalled(false);
    }
    PreparedProjectionFrame prepared = prepare_projection_frame(
        current_snapshot,
        std::span<const ProjectionResourceMapping>(
            resource_mappings.mappings.data(),
            resource_mappings.mappings.size()),
        metadata_pairable,
        interpolation_fraction,
        extra_interpolation_fraction,
        // Released at the hand-over where the runtime has the layer's own
        // queue, in either pipeline: see the note on the release in
        // prepare_frame_generation. The shallow pipeline admits the next
        // pair while this one's real frame is still to be handed over, so
        // joined here that pair's synthesis wait would sit in front of it.
        use_continuous_presenter && state->binding_queue != nullptr);
    // Collected before anything below can reset `prepared`, so every image
    // left acquired is accounted for on every path out of this call.
    PrivateReleaseBatch synthetic_releases;
    PrivateReleaseBatch extra_releases;
    PrivateReleaseBatch current_releases;
    synthetic_releases.session = state.get();
    extra_releases.session = state.get();
    current_releases.session = state.get();
    for (const PreparedProjectionResource& resource : prepared.resources) {
        const PreparedGeneration& deferred = resource.generation;
        if (!deferred.deferred_generation) {
            continue;
        }
        if (deferred.deferred_synthetic != nullptr) {
            synthetic_releases.releases.push_back({
                deferred.deferred_generation,
                deferred.deferred_synthetic,
                deferred.deferred_ticket,
            });
        }
        if (deferred.deferred_extra_synthetic != nullptr) {
            extra_releases.releases.push_back({
                deferred.deferred_generation,
                deferred.deferred_extra_synthetic,
                deferred.deferred_ticket,
            });
        }
        if (deferred.deferred_current != nullptr) {
            current_releases.releases.push_back({
                deferred.deferred_generation,
                deferred.deferred_current,
                deferred.deferred_ticket,
            });
        }
    }
    // Acquire, synthesis and release all ran without the content lock, so the
    // presenter kept submitting throughout. Hold it only across the handoff.
    if (use_continuous_presenter) {
        presenter_content_lock =
            std::unique_lock<std::timed_mutex>(state->presenter_content_mutex);
    }
    GenerationPrepareReason prepare_reason = prepared.reason;
    XrSwapchain failed_prepare_swapchain = prepared.failed_swapchain;
    if (prepared.kind == PreparedGenerationKind::none &&
        should_quarantine_generation_failure(prepare_reason)) {
        xrfg::bridge_flight_logger().event(
            xrfg::BridgeFlightOperation::generation_prepare,
            static_cast<std::int64_t>(prepare_reason),
            handle_value(failed_prepare_swapchain),
            static_cast<std::uint64_t>(prepared.kind),
            (metadata_pairable ? 1u : 0u) |
                (latest_application_frame ? 2u : 0u));
        schedule_generation_quarantine(
            state,
            GenerationQuarantineReason::generation_prepare_failed,
            (static_cast<std::uint64_t>(prepare_reason) << 56) |
                (handle_value(failed_prepare_swapchain) &
                 0x00FFFFFFFFFFFFFFULL));
        return bypass_generation(
            GenerationPrepareReason::structural_quarantine_active);
    }

    GeneratedFrameEndInfo first_generated{};
    GeneratedFrameEndInfo extra_generated{};
    GeneratedFrameEndInfo current_generated{};
    const XrFrameEndInfo* submitted_end_info = end_info;
    bool pair_ready = false;
    // The frame has a second synthetic: every resource made one.
    bool extra_ready = !prepared.resources.empty();
    std::vector<ProjectionResourceDestination> current_destinations;
    std::vector<ProjectionResourceDestination> synthetic_destinations;
    std::vector<ProjectionResourceDestination> extra_destinations;
    current_destinations.reserve(prepared.resources.size());
    synthetic_destinations.reserve(prepared.resources.size());
    extra_destinations.reserve(prepared.resources.size());
    for (const PreparedProjectionResource& resource : prepared.resources) {
        extra_ready = extra_ready &&
            resource.generation.extra_synthetic_handle != XR_NULL_HANDLE;
        extra_destinations.push_back({
            resource.application_swapchain,
            resource.generation.extra_synthetic_handle,
        });
        current_destinations.push_back({
            resource.application_swapchain,
            resource.generation.current_handle,
        });
        synthetic_destinations.push_back({
            resource.application_swapchain,
            resource.generation.synthetic_handle,
        });
    }
    if (prepared.kind == PreparedGenerationKind::prime) {
        if (build_generated_frame_end_info(
                end_info,
                current_snapshot,
                false,
                std::span<const ProjectionResourceDestination>(
                    current_destinations.data(), current_destinations.size()),
                &first_generated)) {
            submitted_end_info = &first_generated.info;
        } else {
            prepare_reason = GenerationPrepareReason::generated_end_info_failed;
            enter_generation_quarantine(
                state,
                GenerationQuarantineReason::generated_end_info_failed);
            prepared = {};
        }
    } else if (prepared.kind == PreparedGenerationKind::pair && previous_snapshot) {
        const bool synthetic_built = build_generated_frame_end_info(
            end_info,
            current_snapshot,
            true,
            std::span<const ProjectionResourceDestination>(
                synthetic_destinations.data(), synthetic_destinations.size()),
            &first_generated);
        const bool current_built = build_generated_frame_end_info(
            end_info,
            current_snapshot,
            false,
            std::span<const ProjectionResourceDestination>(
                current_destinations.data(), current_destinations.size()),
            &current_generated);
        extra_ready = extra_ready && build_generated_frame_end_info(
            end_info,
            current_snapshot,
            true,
            std::span<const ProjectionResourceDestination>(
                extra_destinations.data(), extra_destinations.size()),
            &extra_generated);
        if (synthetic_built && current_built) {
            // The synthetic frame owns the deferred copies: they must reach
            // the queue after it has been handed to the runtime.
            for (const PreparedProjectionResource& resource :
                 prepared.resources) {
                if (resource.generation.synthesizer) {
                    first_generated.pending_current_copies.push_back(
                        {resource.generation.synthesizer,
                         resource.generation.copy_fence_value});
                }
                if (resource.generation.ready_fence) {
                    first_generated.synthetic_ready.push_back(
                        {resource.generation.ready_fence,
                         resource.generation.ready_value});
                }
            }
            submitted_end_info = &first_generated.info;
            pair_ready = true;
        } else {
            prepare_reason = GenerationPrepareReason::generated_end_info_failed;
            enter_generation_quarantine(
                state,
                GenerationQuarantineReason::generated_end_info_failed);
            prepared = {};
        }
    } else if (!prepared.anchor_is_current) {
        clear_generation_continuity(state);
    }

    // DCS Control (0050): the frame whose capture wrote these images.
    first_generated.capture_epoch = frame_capture_epoch;
    current_generated.capture_epoch = frame_capture_epoch;
    // DCS Control (0059): and its own cadence, for the presenter.
    first_generated.cadence_frames = cadence_hold_frames;
    current_generated.cadence_frames = cadence_hold_frames;
    // DCS Control (0063): and the resync offset it was told with.
    first_generated.cadence_resync_periods =
        cadence_frame ? cadence_record->resync_periods : 0;
    current_generated.cadence_resync_periods =
        first_generated.cadence_resync_periods;
    std::shared_ptr<GeneratedFrameEndInfo> presenter_first_frame;
    first_generated.synthetic = pair_ready;
    first_generated.leads_frame = pair_ready;
    first_generated.skip_led = pair_ready && skip_led_frame; // DCS VR Control (0006)
    extra_ready = extra_ready && pair_ready;
    extra_generated.synthetic = extra_ready;
    std::shared_ptr<GeneratedFrameEndInfo> presenter_extra_frame;
    std::shared_ptr<GeneratedFrameEndInfo> presenter_current_frame;
    if (use_continuous_presenter &&
        (prepared.kind == PreparedGenerationKind::prime || pair_ready)) {
        presenter_first_frame =
            make_presenter_owned_frame(std::move(first_generated));
        if (pair_ready) {
            presenter_current_frame =
                make_presenter_owned_frame(std::move(current_generated));
        }
        if (extra_ready) {
            presenter_extra_frame =
                make_presenter_owned_frame(std::move(extra_generated));
        }
        if (!presenter_first_frame ||
            (pair_ready && !presenter_current_frame) ||
            (extra_ready && !presenter_extra_frame)) {
            presenter_first_frame.reset();
            presenter_extra_frame.reset();
            presenter_current_frame.reset();
            extra_ready = false;
            submitted_end_info = end_info;
            pair_ready = false;
            prepare_reason =
                GenerationPrepareReason::presenter_unsafe_composition;
            enter_generation_quarantine(
                state,
                GenerationQuarantineReason::presenter_composition_failed);
            prepared = {};
        } else {
            submitted_end_info = &presenter_first_frame->info;
            // Handed to the frames before they are queued, so the presenter
            // can never see a frame without them. A prime is the current
            // frame alone.
            if (pair_ready) {
                presenter_first_frame->pending_releases =
                    synthetic_releases.take();
                if (presenter_extra_frame) {
                    presenter_extra_frame->pending_releases =
                        extra_releases.take();
                }
                presenter_current_frame->pending_releases =
                    current_releases.take();
            } else {
                presenter_first_frame->pending_releases =
                    current_releases.take();
            }
        }
    }

    xrfg::bridge_flight_logger().event(
        xrfg::BridgeFlightOperation::generation_prepare,
        static_cast<std::int64_t>(prepare_reason),
        handle_value(failed_prepare_swapchain),
        static_cast<std::uint64_t>(prepared.kind),
        (metadata_pairable ? 1u : 0u) |
            (latest_application_frame ? 2u : 0u));

    const auto first_end_token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::downstream_first_end_frame,
        handle_value(session),
        submitted_end_info
            ? static_cast<std::uint64_t>(submitted_end_info->displayTime)
            : 0,
        submitted_end_info ? submitted_end_info->layerCount : 0);
    const auto first_end_started = std::chrono::steady_clock::now();
    XrResult result = XR_SUCCESS;
    // DCS Control (0032): what this frame queued for the presenter.
    std::uint32_t cadence_queued = 0;
    if (use_continuous_presenter) {
        if (pair_ready) {
            // DCS VR Control: adaptive 2X/3X times this frame by its first
            // synthetic; see ReadinessProbe. Taken before the presenter can
            // see the frame.
            ReadinessProbe::Item readiness{};
            // DCS VR Control (0004): 3X off SteamVR steers its release delay
            // on when this frame's first synthetic is written, so it needs
            // the probe whether or not adaptive control is on.
            const bool triple_slack = state->frames_per_application_frame > 2 &&
                !state->dispatch->steamvr_runtime;
            // DCS Control (0078): and at the shallow depth in 2X's shape,
            // once the runtime is seen to wait for a first synthetic's
            // output (HandOverBlock), the lead needs the same moment. Only
            // ready_ns is used: the presenter keeps the hand-over's own time
            // (SessionState::leader_hand_overs), so nothing reaches the 3X
            // slack sink.
            const bool leader_lead = !triple_slack &&
                state->leader_lead_enabled && !state->deep_pipeline &&
                state->frames_per_application_frame == 2 &&
                state->leader_lead_armed.load(std::memory_order_relaxed);
            if ((triple_slack || leader_lead) && !state->readiness_probe) {
                state->readiness_probe = std::make_unique<ReadinessProbe>(
                    state->adaptive_mutex, state->adaptive_controller,
                    state->triple_slack_sink);
            }
            if (state->readiness_probe) {
                for (const auto& ready : presenter_first_frame->synthetic_ready) {
                    if (ready.fence && ready.value != 0) {
                        readiness.fences.push_back(ready.fence);
                        readiness.values.push_back(ready.value);
                    }
                }
                readiness.report_latency = state->adaptive_active.load() &&
                    state->application_released_at !=
                        std::chrono::steady_clock::time_point{};
                readiness.released_at = state->application_released_at;
                // DCS VR Control (0006): not for a frame made under the
                // late-frame skip, whose synthetic is not the first.
                if ((triple_slack || leader_lead) && !readiness.fences.empty() &&
                    !presenter_first_frame->skip_led) {
                    auto lead = std::make_shared<LeadReadiness>();
                    lead->epoch = state->triple_release_epoch.load();
                    presenter_first_frame->lead_readiness = lead;
                    readiness.lead = std::move(lead);
                }
                // DCS Control (0048): the frame_gpu record, from the wait
                // this thread already makes; a frame recorded is waited for
                // on its own account as well.
                if (xrfg::bridge_flight_logger().frame_records()) {
                    readiness.frame_record =
                        state->frame_record_end.load(std::memory_order_relaxed);
                    readiness.frame_record_qpc =
                        state->frame_record_end_qpc.load(std::memory_order_relaxed);
                }
                if (!readiness.report_latency && !readiness.lead &&
                    readiness.frame_record == 0) {
                    readiness.fences.clear();
                }
            }
            // DCS VR Control (0006): a layer of the frame's other than its
            // projections may name a swapchain whose copy was deferred.
            catch_up_bridged_copies(state, &presenter_current_frame->info, false);
            result = enqueue_presenter_pair(
                state,
                presenter_first_frame,
                presenter_extra_frame,
                presenter_current_frame);
            if (XR_SUCCEEDED(result)) {
                cadence_queued = presenter_extra_frame ? 3U : 2U; // 0032
            }
            if (XR_SUCCEEDED(result) && !readiness.fences.empty()) {
                state->readiness_probe->submit(std::move(readiness));
            }
            if (XR_FAILED(result)) {
                // Refused before anything was queued, so nothing else will
                // ever release these.
                run_private_releases(
                    state.get(), presenter_first_frame->pending_releases);
                if (presenter_extra_frame) {
                    run_private_releases(
                        state.get(), presenter_extra_frame->pending_releases);
                }
                run_private_releases(
                    state.get(), presenter_current_frame->pending_releases);
            }
            if (presenter_content_lock.owns_lock()) {
                presenter_content_lock.unlock();
            }
            if (XR_SUCCEEDED(result) && pipelined_presenter_mode) {
                // Let a whole pair stay outstanding. The presenter paces its
                // submissions a display period apart, so any smaller bound
                // puts one of those periods on the application's critical
                // path: waiting for the queue to empty cost both periods and
                // held it to 36/s, waiting for one cost a single period and
                // held it to 34.6/s, with 11.93 ms of every 28.9 ms frame
                // spent blocked here. What should govern the application is
                // its own virtual wait, one pair per two display periods, and
                // that only gets to act once this stops pre-empting it.
                //
                // The pair enqueued here is drained by the time the next
                // one arrives, so this bound does not throttle the steady
                // state -- but it is what releases the application to render
                // its next frame, so it has to move with the admission gate
                // above. Left behind, it waits for two retirements instead of
                // one and hands back the whole period that gate just bought,
                // while the rate stays at two retirements per application
                // frame and the log still reads a clean 45/s.
                // With 3X the whole frame is three submissions.
                // DCS Control (0032): the frame's own, under adaptive
                // cadence.
                result = wait_for_presenter_capacity(
                    state,
                    state->deep_pipeline ? 3 : frames_per_frame);
                // DCS Control (0040): the pair is queued; a bound that ran
                // out only lets the application go on.
                if (result == XR_TIMEOUT_EXPIRED) {
                    result = XR_SUCCESS;
                }
            }
        } else if (presenter_first_frame) {
            catch_up_bridged_copies(state, &presenter_first_frame->info, false); // 0006
            auto request = enqueue_presenter_submission(
                state,
                presenter_first_frame,
                nullptr);
            cadence_queued = request->owned_frame ? 1U : 0U; // 0032
            if (!request->owned_frame) {
                // Refused: the presenter never saw this frame.
                run_private_releases(
                    state.get(), presenter_first_frame->pending_releases);
            }
            if (presenter_content_lock.owns_lock()) {
                presenter_content_lock.unlock();
            }
            // DCS Control (0032): and at adaptive cadence's 1X, whose hold
            // (below) paces the application instead.
            if (state->deep_pipeline || cadence_one) {
                // Enqueue and return, exactly as a pair does. Waiting here
                // blocks the application until the presenter has submitted
                // this frame, which behind a deeper queue is most of the
                // queue: the application must never wait on presentation.
                // Nothing needs the wait. The frame is owned rather than
                // borrowed, so the application's end-frame data does not
                // have to outlive the call - that is what the borrowed path
                // below waits for - and a downstream failure latches in the
                // presenter and fails the next frame call, the same way a
                // pair's does. A refusal is the only result worth returning
                // now, and it is final before the request ever leaves here.
                result = request->owned_frame ? XR_SUCCESS : request->result;
            } else {
                result = wait_for_presenter_submission(state, request, nullptr);
            }
        } else {
            // DCS VR Control (0006): the application's own composition.
            catch_up_bridged_copies(state, nullptr, true, end_info);
            result = submit_borrowed_to_presenter();
            cadence_queued =
                XR_SUCCEEDED(result) && !borrowed_wait_ran_out ? 1U : 0U; // 0032
        }
        note_cadence_queued(cadence_queued); // DCS Control (0032)
    } else {
        // DCS VR Control (0006): the application's own composition, or a
        // generated frame whose other layers may name a deferred swapchain.
        catch_up_bridged_copies(
            state,
            submitted_end_info == end_info ? nullptr : submitted_end_info,
            submitted_end_info == end_info,
            submitted_end_info);
        // DCS VR Control (0008): see translate_lazy_swapchains.
        LazyTranslation lazy_translation;
        const XrFrameEndInfo* const downstream =
            translate_lazy_swapchains(*state, submitted_end_info, lazy_translation);
        join_runtime_queue_to_application(
            state.get(), state->app_end_frame_release_value);
        result = with_runtime_entry(state, [&] {
            return state->fps_overlay
                ? state->fps_overlay->end_frame(downstream, pair_ready)
                : state->dispatch->end_frame(session, downstream);
        });
    }
    const auto first_end_elapsed =
        std::chrono::steady_clock::now() - first_end_started;
    xrfg::bridge_flight_logger().end(
        first_end_token,
        xrfg::BridgeFlightOperation::downstream_first_end_frame,
        result,
        static_cast<std::uint64_t>(prepared.kind),
        pair_ready ? 1u : 0u,
        latest_application_frame ? 1u : 0u);
    if (XR_FAILED(result)) {
        // A rejected display time says nothing about the generation
        // resources. No swapchain changed shape, no private image is in an
        // uncertain ownership phase - the runtime was handed a time it
        // considers past, which is the application's own: MSFS 2024 submits a
        // display time older than the previous frame's after a hitch, 3 times
        // in 2350 frames in one capture. Clear continuity so the next frame
        // primes, and leave the quarantine for failures that really do mean
        // the resources are no longer safe to use. Quarantining cost a full
        // second of generation for each of those three frames.
        if (result == XR_ERROR_TIME_INVALID) {
            clear_generation_continuity(state);
            return result;
        }
        enter_generation_quarantine(
            state,
            GenerationQuarantineReason::downstream_end_failed,
            static_cast<std::uint32_t>(result));
        return result;
    }
    if (pair_ready) {
        state->generation_steady_state_established = true;
    }
    // DCS Control (0032): what this frame queued, for the next frame's
    // admission bound under adaptive cadence, and its cadence for the
    // second's record (adaptive_throughput result=6).
    if (use_continuous_presenter) {
        state->cadence_previous_frames = pair_ready
            ? (presenter_extra_frame ? 3U : 2U)
            : presenter_first_frame ? 1U : 0U;
        if (cadence_frame && (pair_ready || presenter_first_frame)) {
            // Late: told more periods than its cadence, a lost slot carried.
            const std::size_t index =
                cadence_record->told_periods > cadence_record->frames ? 0U
                : !pair_ready                                ? 1U
                : presenter_extra_frame                      ? 3U
                                                             : 2U;
            ++state->cadence_frames_second[index];
        }
    }
    // DCS VR Control (0006): this frame went to the runtime rewritten onto
    // the private swapchains, or it did not; the next releases copy into the
    // runtime's images accordingly. A frame that ends up passed through
    // instead catches them up before it goes down (catch_up_bridged_copies).
    {
        const bool rewritten = prepared.kind == PreparedGenerationKind::prime ||
            pair_ready;
        const XrFrameEndInfo* output = nullptr;
        if (rewritten) {
            if (use_continuous_presenter) {
                output = presenter_current_frame
                    ? &presenter_current_frame->info
                    : presenter_first_frame ? &presenter_first_frame->info
                                            : nullptr;
            } else {
                output = pair_ready ? &current_generated.info
                                    : submitted_end_info;
            }
        }
        update_bridged_copy_deferral(
            state, output != end_info ? output : nullptr);
    }
    if (use_continuous_presenter && !pipelined_presenter_mode) {
        // A frame the layer could not generate from is already handled: it was
        // passed through unchanged above. Demoting the presenter for it buys
        // nothing and costs a great deal, because the promotion that follows
        // is automatic - three throttled waits later the presenter is back.
        //
        // Cyberpunk 2077 through the Luke Ross mod fails one frame in fourteen
        // on the D3D11 interop path, and every one of those failures was
        // isolated: 175 failures in 59 s, 380 in 66 s, never two in a row. So
        // the presenter was stopped and restarted three times a second, 524
        // transitions in one session, each teardown submitting a frame with
        // nothing in it - black until the shutdown frame repeated the last
        // composition, and a stale pose under a newer image afterwards.
        // Neither artifact is worth having, and both exist only because the
        // presenter is being torn down mid-stride.
        //
        // Demote on a run of failures instead, which is what "generation is
        // not working here" actually looks like, using the same count of three
        // the promotion uses in the other direction.
        constexpr std::uint32_t kGenerationFailureDemotionStreak = 3;
        bool demote = false;
        {
            std::scoped_lock lock(state->mutex);
            if (presenter_first_frame) {
                state->generation_failure_streak = 0;
            } else if (++state->generation_failure_streak >=
                       kGenerationFailureDemotionStreak) {
                demote = true;
            }
        }
        if (demote) {
            // Not under state->mutex: stopping the presenter joins its thread.
            stop_continuous_presenter(state);
            std::scoped_lock lock(state->mutex);
            state->steamvr_throttled_wait_streak = 0;
            state->unpaced_wait_streak = 0;
            state->generation_failure_streak = 0;
        }
    }

    consume_application_frame(
        state,
        current_snapshot.display_time,
        consume_in_submission_order);
    if (!use_continuous_presenter && pair_ready && application_display_period &&
        !pipelined_presenter_mode &&
        xrfg::should_enter_generation_cooldown(
            state->optical_flow_backend ==
                xrfg::D3D12OpticalFlowBackend::nvidia,
            first_end_elapsed,
            *application_display_period)) {
        {
            std::scoped_lock lock(state->mutex);
            state->generation_resume_display_time =
                generation_resume_time(current_snapshot.display_time);
        }
        clear_generation_continuity(state);
        return result;
    }
    if (prepared.anchor_is_current) {
        std::scoped_lock lock(state->mutex);
        state->previous_projection = current_snapshot;
    } else {
        std::scoped_lock lock(state->mutex);
        state->previous_projection.reset();
    }

    if (!use_continuous_presenter &&
        pipelined_presenter_start_requested) {
        std::shared_ptr<GeneratedFrameEndInfo> seed_frame;
        if (pair_ready) {
            seed_frame = make_presenter_owned_frame(
                std::move(current_generated));
        } else if (prepared.kind == PreparedGenerationKind::prime) {
            seed_frame = make_presenter_owned_frame(
                std::move(first_generated));
        }
        const XrResult start_result =
            start_requested_pipelined_presenter(std::move(seed_frame));
        return XR_FAILED(start_result) ? start_result : result;
    }

    // DCS Control (0032): adaptive cadence's 1X. The frame went out alone and
    // is held as a pair is (below), for its own cadence: one presenter frame.
    if (use_continuous_presenter && cadence_one && presenter_first_frame &&
        !pair_ready && XR_SUCCEEDED(result)) {
        frame_call_lock.unlock();
        static_cast<void>(wait_for_presenter_pair(state, 1U, true)); // 0050
        return result;
    }

    if (!pair_ready) {
        return result;
    }

    if (use_continuous_presenter) {
        // The once-per-pair hold. The layer submits one pair per application
        // frame and a pair costs two presenter frames, so without this an
        // application that renders faster than half the display rate produces
        // frames the pairing has no room for - they lose the history ring's
        // capture slot and are rendered and thrown away.
        //
        // It sits here rather than in the virtual wait for two reasons. The
        // frame is already handed over, so the presenter has composition to
        // work with and its count keeps advancing - gating the wait instead
        // deadlocked on the first frame, before anything had been enqueued.
        // And the application is released at the top of its next period rather
        // than the end of this one, so it renders straight away and synthesis
        // is queued with most of a period still in front of it.
        //
        // The frame lock goes first: an application whose wait runs on another
        // thread must not be shut out of xrWaitFrame while this waits.
        //
        // Unless this frame was already held at admission.
        // DCS Control (0032): under adaptive cadence, for the frame's own
        // cadence.
        frame_call_lock.unlock();
        if (!presenter_hold_at_admission(*state)) {
            static_cast<void>(
                wait_for_presenter_pair(state, cadence_hold_frames, true)); // 0050
        }
        return result;
    }

    // The synthetic has gone downstream; submit its current copy before the
    // cycle that hands the runtime the frame which reads it.
    for (const auto& pending : first_generated.pending_current_copies) {
        if (pending.synthesizer) {
            static_cast<void>(pending.synthesizer->flush_current_copy(
                state->d3d12_synthesis_queue
                    ? runtime_queue(*state)
                    : nullptr,
                pending.fence_value));
        }
    }
    // 3X: the second synthetic takes a cycle of its own first, and the
    // runtime's held wait with it where there is one.
    bool extra_cycle_completed = true;
    if (extra_ready) {
        extra_cycle_completed = submit_current_cycle(
            state,
            extra_generated.info,
            adopt_outstanding_wait
                ? std::optional<XrFrameState>(state->last_inline_frame_state)
                : std::nullopt,
            true).completed;
    }
    const auto current_cycle_started = std::chrono::steady_clock::now();
    const InternalCycleResult current_cycle = submit_current_cycle(
        state,
        current_generated.info,
        adopt_outstanding_wait && !extra_ready
            ? std::optional<XrFrameState>(state->last_inline_frame_state)
            : std::nullopt);
    if (adopt_outstanding_wait) {
        // frame_call_mutex is held on the inline path, so these are seen in
        // order by the application's next begin.
        state->runtime_frame_waited_unbegun = false;
        state->application_begin_needs_wait = true;
    }
    // How far apart the runtime actually received the two frames of this
    // pair: from the synthetic's hand-over completing to the real frame's.
    // With a second synthetic, from that one's hand-over.
    const auto inline_pair_gap = std::chrono::steady_clock::now() -
        (extra_ready ? current_cycle_started
                     : first_end_started + first_end_elapsed);
    if (!current_cycle.completed || !extra_cycle_completed) {
        // The synthetic submission has already completed. A transient runtime
        // failure in the optional second cycle is recovered by the established
        // continuity reset; treating it as a structural resize would retain a
        // private image in an uncertain ownership phase for the whole timeout.
        clear_generation_continuity(state);
    } else if (!presenter_forbidden(*state) &&
               (steamvr_wait_requires_continuous_presenter(
                    state,
                    current_cycle) ||
                runtime_wait_lacks_pacing(state) ||
                inline_pair_lands_in_one_scanout(state, inline_pair_gap))) {
        // Request the promotion; do not perform it here. submit_current_cycle
        // has already submitted this frame, so seeding a freshly started
        // presenter thread with it handed a second owner to composition layers
        // and private swapchain leases that this frame still holds. The next
        // xrEndFrame starts the presenter through the same path the pipelined
        // promotion uses, before the inline cycle runs and with a frame nothing
        // else has submitted.
        state->steamvr_presenter_start_requested = true;
    }
    return XR_FAILED(current_cycle.result) ? current_cycle.result : result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_get_instance_proc_addr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
    return guard_c_api_boundary([&] {
        return layer_get_instance_proc_addr_impl(instance, name, function);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_create_api_layer_instance(
    const XrInstanceCreateInfo* create_info,
    const XrApiLayerCreateInfo* layer_info,
    XrInstance* instance) {
    // DCS Control (0063): the flight log's writer thread again if an earlier
    // last xrDestroyInstance stopped it and the layer stayed loaded.
    xrfg::bridge_flight_logger().resume_writer();
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::instance_create);
    const XrResult result = guard_c_api_boundary([&] {
        return layer_create_api_layer_instance_impl(create_info, layer_info, instance);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::instance_create,
        result,
        instance && XR_SUCCEEDED(result) ? handle_value(*instance) : 0);
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_instance(XrInstance instance) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::instance_destroy,
        handle_value(instance));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_destroy_instance_impl(instance);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::instance_destroy,
        result,
        handle_value(instance));
    // DCS Control (0063): the last instance gone, the loader unloads the
    // layer next (under the loader lock). The flight log's writer thread is
    // stopped and joined here, outside that lock, so no thread of the log
    // runs in the module when it is unmapped; the log goes on synchronously
    // and the static destructor only closes the file.
    // DCS Control (0065): and the close record is written and flushed here,
    // since DCS's exit never runs that destructor.
    bool no_instance_left = false;
    {
        std::scoped_lock lock(g_state_mutex);
        no_instance_left = g_instances.empty();
    }
    if (no_instance_left) {
        xrfg::bridge_flight_logger().stop_writer();
    }
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_create_session(
    XrInstance instance,
    const XrSessionCreateInfo* create_info,
    XrSession* session) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::session_create,
        handle_value(instance));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_create_session_impl(instance, create_info, session);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::session_create,
        result,
        handle_value(instance),
        session && XR_SUCCEEDED(result) ? handle_value(*session) : 0);
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_session(XrSession session) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::session_destroy,
        handle_value(session));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_destroy_session_impl(session);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::session_destroy,
        result,
        handle_value(session));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_begin_session(
    XrSession session,
    const XrSessionBeginInfo* begin_info) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::session_begin,
        handle_value(session));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_begin_session_impl(session, begin_info);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::session_begin,
        result,
        handle_value(session));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_end_session(XrSession session) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::session_end,
        handle_value(session));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_end_session_impl(session);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::session_end,
        result,
        handle_value(session));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_wait_frame(
    XrSession session,
    const XrFrameWaitInfo* wait_info,
    XrFrameState* frame_state) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_wait_frame,
        handle_value(session));
    ApplicationBlockedScope blocked; // DCS VR Control (0004)
    const XrResult result = guard_c_api_boundary([&] {
        return layer_wait_frame_impl(session, wait_info, frame_state);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_wait_frame,
        result,
        frame_state && XR_SUCCEEDED(result)
            ? static_cast<std::uint64_t>(frame_state->predictedDisplayTime)
            : 0,
        frame_state && XR_SUCCEEDED(result)
            ? static_cast<std::uint64_t>(frame_state->predictedDisplayPeriod)
            : 0,
        frame_state && XR_SUCCEEDED(result) ? frame_state->shouldRender : 0);
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_begin_frame(
    XrSession session,
    const XrFrameBeginInfo* begin_info) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_begin_frame,
        handle_value(session));
    ApplicationBlockedScope blocked; // DCS VR Control (0004)
    const XrResult result = guard_c_api_boundary([&] {
        return layer_begin_frame_impl(session, begin_info);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_begin_frame,
        result,
        handle_value(session));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_create_swapchain(
    XrSession session,
    const XrSwapchainCreateInfo* create_info,
    XrSwapchain* swapchain) {
    return guard_c_api_boundary([&] {
        return layer_create_swapchain_impl(session, create_info, swapchain);
    });
}

// A composition layer names a space, and at any pipeline depth above zero a
// submission naming one can still be queued when the application destroys it.
// The runtime then rejects that submission, presenter_failure latches, and
// every later frame call fails for the life of the session - seen as the
// session freezing on recentre, which is when MSFS rebuilds its reference
// space. Settle the presenter first so nothing queued names this handle.
//
// Upstream never needed this because the application waited for the queue to
// empty inside xrEndFrame; it does not any more.
XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_space(XrSpace space) {
    return guard_c_api_boundary([&]() -> XrResult {
        std::shared_ptr<Dispatch> dispatch;
        std::vector<std::shared_ptr<SessionState>> sessions;
        {
            std::scoped_lock lock(g_state_mutex);
            for (const auto& [handle, session] : g_sessions) {
                static_cast<void>(handle);
                if (session) {
                    sessions.push_back(session);
                    dispatch = session->dispatch;
                }
            }
        }
        if (!dispatch || dispatch->destroy_space == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        std::sort(sessions.begin(), sessions.end(), [](const auto& a, const auto& b) {
            return handle_value(a->handle) < handle_value(b->handle);
        });
        std::vector<PresenterResourceLifetimeGuard> guards;
        guards.reserve(sessions.size());
        for (const auto& session : sessions) {
            guards.emplace_back(session);
        }
        return dispatch->destroy_space(space);
    });
}

// Pure observation. The event is forwarded exactly as the runtime produced it
// and is never consumed, reordered or synthesized: the application sees the
// same queue it would without the layer.
//
// It exists because a session that stops being displayed is invisible from
// everywhere else in this layer. When a runtime drops a session out of the
// visible state it reports shouldRender=false and stops blocking xrWaitFrame,
// the application stops submitting projection layers, and generation fails
// open - which in a capture is indistinguishable from the layer breaking. A
// captured MSFS 2024 session did exactly that 104 s in and never recovered,
// and nothing in the log could say whether the runtime or the layer started
// it. The state transition is the answer, and the layer only sees it here.
XRAPI_ATTR XrResult XRAPI_CALL layer_poll_event(
    XrInstance instance,
    XrEventDataBuffer* event_data) {
    return guard_c_api_boundary([&]() -> XrResult {
        const auto dispatch = find_dispatch(instance);
        if (!dispatch || dispatch->poll_event == nullptr) {
            return XR_ERROR_FUNCTION_UNSUPPORTED;
        }
        XrResult result = dispatch->poll_event(instance, event_data);
        // DCS VR Control (0008): the visibility mask changed. Sessions fetch
        // it again; the event is the layer's alone when it enabled the
        // extension, and the next one is handed on instead.
        while (result == XR_SUCCESS && event_data != nullptr &&
               event_data->type == XR_TYPE_EVENT_DATA_VISIBILITY_MASK_CHANGED_KHR) {
            const auto* changed =
                reinterpret_cast<const XrEventDataVisibilityMaskChangedKHR*>(event_data);
            dispatch->visibility_mask_version.fetch_add(1, std::memory_order_acq_rel);
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::visibility_mask,
                3,
                changed->viewIndex,
                0,
                0);
            if (!dispatch->visibility_mask_added) {
                break;
            }
            event_data->type = XR_TYPE_EVENT_DATA_BUFFER;
            event_data->next = nullptr;
            result = dispatch->poll_event(instance, event_data);
        }
        // XR_EVENT_UNAVAILABLE is the common answer and carries no buffer, so
        // this costs one comparison on the overwhelming majority of calls.
        if (result == XR_SUCCESS && event_data != nullptr &&
            event_data->type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto* state_changed =
                reinterpret_cast<const XrEventDataSessionStateChanged*>(
                    event_data);
            xrfg::bridge_flight_logger().event(
                xrfg::BridgeFlightOperation::session_state,
                static_cast<std::int64_t>(state_changed->state),
                handle_value(state_changed->session),
                static_cast<std::uint64_t>(state_changed->time),
                0);
            // DCS Control (0060): the runtime stopping the session stands
            // the 1X deadline down (cadence_application_idle_now) until it
            // is READY again.
            if (state_changed->state == XR_SESSION_STATE_STOPPING ||
                state_changed->state == XR_SESSION_STATE_LOSS_PENDING ||
                state_changed->state == XR_SESSION_STATE_EXITING ||
                state_changed->state == XR_SESSION_STATE_READY) {
                if (const auto session_state = find_session(state_changed->session)) {
                    session_state->application_session_ending.store(
                        state_changed->state != XR_SESSION_STATE_READY,
                        std::memory_order_relaxed);
                }
            }
            // Reaching VISIBLE is the runtime saying this session is being
            // shown, which is the proof the delivery connection waits for. A
            // session that is only ever built to be measured and destroyed
            // stops at READY and never opens one. Named rather than compared:
            // STOPPING and EXITING sort above VISIBLE and mean the opposite.
            if (state_changed->state == XR_SESSION_STATE_VISIBLE ||
                state_changed->state == XR_SESSION_STATE_FOCUSED) {
                if (const auto session_state =
                        find_session(state_changed->session)) {
                    if (session_state->steamvr_delivery) {
                        session_state->steamvr_delivery->mark_established();
                    }
                    // DCS Control (0029): the runtime focusing the session
                    // (the headset back on, say) re-arms the stall latch.
                    if (state_changed->state == XR_SESSION_STATE_FOCUSED) {
                        bool stall_rearmed = false;
                        {
                            std::scoped_lock presenter_lock(
                                session_state->presenter_mutex);
                            stall_rearmed =
                                rearm_generation_stall_locked(*session_state);
                        }
                        if (stall_rearmed) {
                            log_generation_stall_rearmed(3);
                        }
                    }
                }
            }
        }
        return result;
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_destroy_swapchain(XrSwapchain swapchain) {
    return guard_c_api_boundary([&] {
        return layer_destroy_swapchain_impl(swapchain);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_enumerate_swapchain_images(
    XrSwapchain swapchain,
    std::uint32_t image_capacity_input,
    std::uint32_t* image_count_output,
    XrSwapchainImageBaseHeader* images) {
    return guard_c_api_boundary([&] {
        return layer_enumerate_swapchain_images_impl(
            swapchain,
            image_capacity_input,
            image_count_output,
            images);
    });
}

XRAPI_ATTR XrResult XRAPI_CALL layer_acquire_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageAcquireInfo* acquire_info,
    std::uint32_t* index) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_swapchain_acquire,
        handle_value(swapchain));
    ApplicationBlockedScope blocked; // DCS VR Control (0004)
    const XrResult result = guard_c_api_boundary([&] {
        return layer_acquire_swapchain_image_impl(swapchain, acquire_info, index);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_swapchain_acquire,
        result,
        handle_value(swapchain),
        index && XR_SUCCEEDED(result) ? *index : 0);
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_wait_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageWaitInfo* wait_info) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_swapchain_wait,
        handle_value(swapchain),
        wait_info ? static_cast<std::uint64_t>(wait_info->timeout) : 0);
    ApplicationBlockedScope blocked; // DCS VR Control (0004)
    const XrResult result = guard_c_api_boundary([&] {
        return layer_wait_swapchain_image_impl(swapchain, wait_info);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_swapchain_wait,
        result,
        handle_value(swapchain));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_release_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageReleaseInfo* release_info) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_swapchain_release,
        handle_value(swapchain));
    const XrResult result = guard_c_api_boundary([&] {
        return layer_release_swapchain_image_impl(swapchain, release_info);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_swapchain_release,
        result,
        handle_value(swapchain));
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL layer_end_frame(
    XrSession session,
    const XrFrameEndInfo* end_info) {
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::application_end_frame,
        handle_value(session),
        end_info ? static_cast<std::uint64_t>(end_info->displayTime) : 0,
        end_info ? end_info->layerCount : 0);
    const XrResult result = guard_c_api_boundary([&] {
        return layer_end_frame_impl(session, end_info);
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::application_end_frame,
        result,
        handle_value(session),
        end_info ? static_cast<std::uint64_t>(end_info->displayTime) : 0,
        end_info ? end_info->layerCount : 0);
    return result;
}

}  // namespace

extern "C" __declspec(dllexport) XRAPI_ATTR XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loader_info,
    const char* layer_name,
    XrNegotiateApiLayerRequest* layer_request) {
    if (const auto delegated = optiscaler_bootstrap::negotiate(
            loader_info, layer_name, layer_request)) {
        return *delegated;
    }
    xrfg::initialize_bridge_flight_logger();
    const auto token = xrfg::bridge_flight_logger().begin(
        xrfg::BridgeFlightOperation::negotiation,
        loader_info ? loader_info->minInterfaceVersion : 0,
        loader_info ? loader_info->maxInterfaceVersion : 0,
        loader_info ? loader_info->maxApiVersion : 0);
    const XrResult result = guard_c_api_boundary([&] {
        if (loader_info == nullptr || layer_request == nullptr || layer_name == nullptr ||
            std::strcmp(layer_name, kLayerName) != 0 ||
            loader_info->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
            loader_info->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
            loader_info->structSize != sizeof(XrNegotiateLoaderInfo) ||
            layer_request->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
            layer_request->structVersion != XR_API_LAYER_INFO_STRUCT_VERSION ||
            layer_request->structSize != sizeof(XrNegotiateApiLayerRequest)) {
            return XR_ERROR_INITIALIZATION_FAILED;
        }

        if (loader_info->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION ||
            loader_info->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION ||
            loader_info->minApiVersion > kLayerApiVersion ||
            loader_info->maxApiVersion < kLayerApiVersion) {
            return XR_ERROR_INITIALIZATION_FAILED;
        }

        layer_request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
        layer_request->layerApiVersion = kLayerApiVersion;
        layer_request->getInstanceProcAddr = layer_get_instance_proc_addr;
        layer_request->createApiLayerInstance = layer_create_api_layer_instance;
        return XR_SUCCESS;
    });
    xrfg::bridge_flight_logger().end(
        token,
        xrfg::BridgeFlightOperation::negotiation,
        result,
        layer_request ? layer_request->layerInterfaceVersion : 0,
        layer_request ? layer_request->layerApiVersion : 0);
    return result;
}
