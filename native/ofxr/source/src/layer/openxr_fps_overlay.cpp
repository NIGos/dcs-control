#include "xrfg/openxr_fps_overlay.hpp"
#include "xrfg/helmet_view.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/pose_drift.hpp"
#include "xrfg/steamvr_delivery.hpp"
#include "xrfg/joystick_buttons.hpp" // DCS Control (0227)
#include "xrfg/dcsvr_flight_keys.h" // DCS Control
#include <openxr/openxr_platform.h>
#include <windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace xrfg {
using Microsoft::WRL::ComPtr;
namespace {
std::int64_t now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
template<class T> bool load(PFN_xrGetInstanceProcAddr get, XrInstance instance,
                          const char* name, T& output) {
    PFN_xrVoidFunction function{};
    if (!get || XR_FAILED(get(instance, name, &function)) || !function) return false;
    output = reinterpret_cast<T>(function);
    return true;
}
// DCS VR Control passes these to the game. Missing or "0:0" leaves the panel
// without a key; DCSVR_DIAG_OVERLAY=1 starts it visible. Neither is persisted.
std::string environment(const char* name) {
    char text[32]{};
    const auto length = GetEnvironmentVariableA(name, text, sizeof(text));
    return length > 0 && length < sizeof(text) ? std::string(text, length) : std::string();
}
std::atomic<bool (*)(const DiagnosticHotkey&)> keys_for_tests{nullptr};
bool for_dcs(const DiagnosticHotkey& key) noexcept {
    return keys_for_tests.load(std::memory_order_relaxed) || diagnostic_hotkey_for_dcs(key, dcsvr_keys::DcsInFront);
}
}

struct OpenXrFpsOverlay::Impl {
    XrInstance instance{};
    XrSession session{};
    XrSystemId system{};
    PFN_xrGetInstanceProcAddr get{};
    PFN_xrEndFrame downstream_end{};
    PFN_xrCreateReferenceSpace create_space{};
    PFN_xrDestroySpace destroy_space{};
    PFN_xrCreateSwapchain create_swapchain{};
    PFN_xrDestroySwapchain destroy_swapchain{};
    PFN_xrEnumerateSwapchainFormats enumerate_formats{};
    PFN_xrEnumerateSwapchainImages enumerate_images{};
    PFN_xrAcquireSwapchainImage acquire{};
    PFN_xrWaitSwapchainImage wait{};
    PFN_xrReleaseSwapchainImage release{};
    PFN_xrGetSystemProperties system_properties{};
    std::filesystem::path ini;
    std::atomic<OverlayIniSource> ini_source{nullptr}; // DCS Control (0149)
    mutable std::mutex mutex;
    FpsCounter counter;
    // Application frames, for the panel's app -> out comparison.
    FpsCounter application_counter;
    FpsOverlayPosition position{FpsOverlayPosition::upper_right};
    // DCS Control (0076): the diagnostic panel's own corner ([overlay]
    // panel_position); off or absent: it follows the counter's, as before.
    FpsOverlayPosition panel_position{FpsOverlayPosition::off};
    std::int64_t next_refresh{};
    bool attempted{}, initialized{}, disabled{};
    // The number the overlay draws is what the headset received where that
    // can be known, and what was submitted everywhere else. Only SteamVR
    // reports the former. Borrowed: the session owns it, because the presenter
    // reads the vsync anchor from the same connection.
    SteamVrDelivery* delivery{};
    XrSpace space{};
    std::uint32_t max_layers{}, max_width{}, max_height{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    OverlayPlacement placement{};
    bool placement_valid{};
    ComPtr<ID3D12Device> device12;
    ComPtr<ID3D12CommandQueue> queue12;
    ComPtr<ID3D12Fence> fence12;
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11DeviceContext4> context11;
    ComPtr<ID3D11Multithread> multithread11;
    ComPtr<ID3D11Fence> fence11;
    std::uint64_t next_fence{1}, last_fence{};
    HANDLE event{};
    struct Image {
        ComPtr<ID3D12Resource> texture12, upload;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D11Texture2D> texture11;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        std::uint64_t fence_value{};
    };
    // One small swapchain and its quad. The counter's is made with the
    // overlay; the diagnostic panel's only when it is first shown, so a
    // session that never opens it holds no extra swapchain.
    struct Surface {
        XrSwapchain swapchain{};
        std::uint32_t index{}, width{}, height{};
        bool attempted{}, ready{}, image_valid{}, acquired{}, waited{}, failed{};
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        std::vector<Image> images;
    };
    Surface number;
    Surface panel;
    // What the panel's image holds: the key's line alone, not the whole panel.
    bool panel_image_line{};
    bool panel_was_shown{};
    // Pixels drawn but not uploaded yet (the presenter was in the runtime, no
    // image was free): tried again on every application frame until uploaded,
    // drawn anew or hidden.
    struct Unsent {
        std::vector<std::uint32_t> number, panel;
        bool panel_line{};
    } unsent;
    // No additional lookup, images, space, or runtime calls for ordinary sessions.
    struct Probe {
        Surface cross;
        PFN_xrLocateSpace locate{};
        helmet_view::Samples samples;
        helmet_view::LastGood held;
        std::uint64_t epoch{};
        unsigned step{};
        bool submitted{}, refused{};
    };
    std::unique_ptr<Probe> probe;
    DiagnosticToggle toggle;
    DiagnosticHotkey hotkey;
    // DCS Control (0227, GitHub #71): the joystick buttons bound to the
    // in-flight keys, polled on a thread of their own (none bound: no thread,
    // winmm not loaded); hotkey's slot there, -1 for a keyboard key.
    std::unique_ptr<JoystickButtons> joysticks;
    int hotkey_joystick{-1};
    // DCS Control (0228, GitHub #68): the frame generation key
    // (DCSVR_FG_HOTKEY), its joystick slot, its last state (the press is an
    // edge), the layer's handler (none: the key is not read), and the line
    // shown for a moment after it, until flash_until (0 none).
    DiagnosticHotkey fg_hotkey;
    int fg_joystick{-1};
    bool fg_was_down{};
    FgModeKeyHandler fg_handler;
    DiagnosticHotkey helmet_hotkey;
    int helmet_joystick{-1};
    bool helmet_was_down{};
    HelmetKeyHandler helmet_handler;
    bool helmet_flash{};
    std::string flash_text;
    std::int64_t flash_until{};
    [[nodiscard]] bool flashing(std::int64_t now) const noexcept { return flash_until != 0 && now < flash_until; }
    // The panel is drawn: toggled on, or the key's line for a moment.
    [[nodiscard]] bool panel_shown(std::int64_t now) const noexcept { return toggle.visible() || flashing(now); }
    // DCS Control: presses of the two keys that the app's reader of the
    // joystick combinations hands over without the keyboard. Beside the key,
    // never instead of it; nothing is waited for (two loads per frame).
    dcsvr_flight_keys::Listener panel_presses, fg_presses;
    // Held now: the key with exactly its modifiers, or the bound button.
    [[nodiscard]] bool key_down(const DiagnosticHotkey& key, int joystick_slot) const noexcept {
        if (const auto test = keys_for_tests.load(std::memory_order_relaxed)) return test(key);
        if (key.joystick()) return joysticks && joysticks->down(joystick_slot);
        return diagnostic_hotkey_down(key, dcsvr_keys::KeyDown);
    }
    GenerationStatus generation;
    // DCS VR Control (0007).
    VramStatus vram;
    bool show_vram{};
    OverlayPlacement panel_placement{};
    HANDLE status_mapping{};
    const DcsVrStatusV1* status_view{};
    // DCS Control (0013): DcsQvCull.dll's status export, looked up again while
    // the module is absent (DCS loads it from a Lua hook, after OpenXR starts).
    using EngineStatusFn = unsigned long long(__cdecl*)();
    EngineStatusFn engine_status{};
    // DCS Control (0016): a reference on the module that exports the
    // status function, so a Lua FreeLibrary cannot leave it dangling.
    HMODULE engine_module{};
    std::uint64_t next_engine_lookup_ms{};
    DiagnosticHotkey engine_hotkey;
    // DCS Control (0229, GitHub #73): the parts off by themselves and their
    // names, from the same module; read at most once a second while the panel
    // is shown, the names only when the module is first found.
    EngineStatusFn engine_off_status{};
    HMODULE engine_off_module{};
    std::uint64_t next_engine_off_lookup_ms{}, next_engine_off_read_ms{};
    std::uint64_t engine_off_bits{};
    std::string engine_off_name_table[64];
    EngineOffTracker engine_off_tracker;
    // DCS Control (0025): the dual camera's status export in the same module.
    EngineStatusFn dual_camera_status{};
    HMODULE dual_camera_module{};
    std::uint64_t next_dual_camera_lookup_ms{};
    // DCS Control (0015): the pupil shift layer's status export, looked up the same way.
    EngineStatusFn pupil_status{};
    HMODULE pupil_module{};
    std::uint64_t next_pupil_lookup_ms{};
    DiagnosticHotkey pupil_hotkey;
    DiagnosticHotkey depth_hotkey; // DCS Control (0017)
    // DCS Control (0018): the layer's eye distance and the bundled Quad Views'
    // periphery status, each with its own module reference.
    EngineStatusFn pupil_ipd{};
    HMODULE pupil_ipd_module{};
    std::uint64_t next_ipd_lookup_ms{};
    EngineStatusFn periphery_status{};
    HMODULE periphery_module{};
    std::uint64_t next_periphery_lookup_ms{};
    // 0020: the update counter (bits 48-55) and when it last moved.
    unsigned periphery_counter{0x100};
    // DCS Control (0023): Far depth's status, from the same Quad Views module.
    EngineStatusFn far_depth_status{};
    bool far_depth_extended{};
    DiagnosticHotkey far_depth_hotkey; // 0024
    HMODULE far_depth_module{};
    std::uint64_t next_far_depth_lookup_ms{};
    std::uint64_t periphery_moved_ms{};
    std::uint64_t next_status_open_ms{};
    RuntimeGate runtime_gate; // DCS Control (0042)
    // DCS Control (0045): end_frame calls inside the runtime's xrEndFrame
    // (downstream_end) now. The runtime-entry gate passes everything through
    // in a bridged D3D11 session (DCS: the session's D3D11 device went to the
    // bridge), so the presenter's xrEndFrame and an upload's swapchain calls
    // could overlap; an upload skips its next runtime call while this is set
    // (never waits: the presenter takes the overlay's lock around it).
    std::atomic<std::uint32_t> presenting{};

    ~Impl() {
        // Only teardown waits for this overlay's last upload. No global queue
        // drain, no runtime frame calls, no application-owned handle retention.
        if (last_fence && event) {
            HRESULT result = S_OK;
            if (fence12 && fence12->GetCompletedValue() < last_fence)
                result = fence12->SetEventOnCompletion(last_fence, event);
            else if (fence11 && fence11->GetCompletedValue() < last_fence)
                result = fence11->SetEventOnCompletion(last_fence, event);
            else result = S_FALSE;
            // A GPU that has stopped must not hold the session's end: what it may still write stays alive then.
            if (result == S_OK && WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) keep_uploads();
        }
        if (probe && probe->cross.swapchain && destroy_swapchain) destroy_swapchain(probe->cross.swapchain);
        if (panel.swapchain && destroy_swapchain) destroy_swapchain(panel.swapchain);
        if (number.swapchain && destroy_swapchain) destroy_swapchain(number.swapchain);
        if (space && destroy_space) destroy_space(space);
        if (event) CloseHandle(event);
        if (status_view) UnmapViewOfFile(status_view);
        if (status_mapping) CloseHandle(status_mapping);
        if (engine_module) FreeLibrary(engine_module);
        if (engine_off_module) FreeLibrary(engine_off_module);
        if (dual_camera_module) FreeLibrary(dual_camera_module);
        if (pupil_module) FreeLibrary(pupil_module);
        if (pupil_ipd_module) FreeLibrary(pupil_ipd_module);
        if (periphery_module) FreeLibrary(periphery_module);
        if (far_depth_module) FreeLibrary(far_depth_module);
    }

    // Never freed: the uploads' lists, buffers and images, their fence and its
    // event; the swapchains go with the session.
    void keep_uploads() noexcept {
        for (Surface* surface : {&number, &panel, probe ? &probe->cross : nullptr}) {
            if (!surface) continue;
            for (Image& image : surface->images) {
                static_cast<void>(image.texture12.Detach());
                static_cast<void>(image.upload.Detach());
                static_cast<void>(image.allocator.Detach());
                static_cast<void>(image.list.Detach());
                static_cast<void>(image.texture11.Detach());
            }
            surface->swapchain = XR_NULL_HANDLE;
        }
        static_cast<void>(fence12.Detach());
        static_cast<void>(fence11.Detach());
        event = nullptr;
    }

    // DCS Control (0016): GetModuleHandleExW with flags 0 takes a module
    // reference, which the caller keeps for as long as it calls `name`.
    template <typename Fn>
    static Fn lookup_export(const wchar_t* module_name, const char* name, HMODULE& module) {
        if (!GetModuleHandleExW(0, module_name, &module)) {
            module = nullptr;
            return nullptr;
        }
        auto function = reinterpret_cast<Fn>(GetProcAddress(module, name));
        if (!function) {
            FreeLibrary(module);
            module = nullptr;
        }
        return function;
    }

    bool create_surface(Surface& surface, std::uint32_t surface_width, std::uint32_t surface_height) {
        if (surface.attempted) return surface.ready;
        surface.attempted = true;
        if (surface_width > max_width || surface_height > max_height) return false;
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
            XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        info.format = format;
        info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
        info.width = surface_width;
        info.height = surface_height;
        if (XR_FAILED(create_swapchain(session, &info, &surface.swapchain))) { surface.swapchain = XR_NULL_HANDLE; return false; }
        std::uint32_t count{};
        if (XR_FAILED(enumerate_images(surface.swapchain, 0, &count, nullptr)) || !count || count > 64) return false;
        surface.images.resize(count);
        if (device11) {
            std::vector<XrSwapchainImageD3D11KHR> buffers(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
            if (XR_FAILED(enumerate_images(surface.swapchain, count, &count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(buffers.data())))) return false;
            for (std::size_t i = 0; i < surface.images.size(); ++i) {
                surface.images[i].texture11 = buffers[i].texture;
                if (!surface.images[i].texture11) return false;
            }
        } else {
            std::vector<XrSwapchainImageD3D12KHR> buffers(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
            if (XR_FAILED(enumerate_images(surface.swapchain, count, &count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(buffers.data())))) return false;
            for (std::size_t i = 0; i < surface.images.size(); ++i) {
                auto& image = surface.images[i];
                image.texture12 = buffers[i].texture;
                if (!image.texture12) return false;
                const auto desc = image.texture12->GetDesc();
                UINT64 bytes{};
                device12->GetCopyableFootprints(&desc, 0, 1, 0, &image.footprint, nullptr, nullptr, &bytes);
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                D3D12_RESOURCE_DESC upload_desc{};
                upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                upload_desc.Width = bytes;
                upload_desc.Height = upload_desc.DepthOrArraySize = upload_desc.MipLevels = 1;
                upload_desc.SampleDesc.Count = 1;
                upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (FAILED(device12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&image.upload))) ||
                    FAILED(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&image.allocator))) ||
                    FAILED(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, image.allocator.Get(),
                        nullptr, IID_PPV_ARGS(&image.list))) || FAILED(image.list->Close())) return false;
            }
        }
        surface.width = surface_width;
        surface.height = surface_height;
        surface.quad.space = space;
        surface.quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        surface.quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        surface.quad.subImage.swapchain = surface.swapchain;
        surface.quad.subImage.imageRect.extent = {static_cast<std::int32_t>(surface_width), static_cast<std::int32_t>(surface_height)};
        surface.quad.pose.orientation.w = 1;
        surface.ready = true;
        return true;
    }

    bool initialize(std::uint32_t eye_width) {
        if (attempted) return initialized;
        attempted = true;
        if ((!device11 && (!device12 || !queue12)) || !system) return false;
        if (!load(get, instance, "xrCreateReferenceSpace", create_space) ||
            !load(get, instance, "xrDestroySpace", destroy_space) ||
            !load(get, instance, "xrCreateSwapchain", create_swapchain) ||
            !load(get, instance, "xrDestroySwapchain", destroy_swapchain) ||
            !load(get, instance, "xrEnumerateSwapchainFormats", enumerate_formats) ||
            !load(get, instance, "xrEnumerateSwapchainImages", enumerate_images) ||
            !load(get, instance, "xrAcquireSwapchainImage", acquire) ||
            !load(get, instance, "xrWaitSwapchainImage", wait) ||
            !load(get, instance, "xrReleaseSwapchainImage", release) ||
            !load(get, instance, "xrGetSystemProperties", system_properties)) return false;
        XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
        if (XR_FAILED(system_properties(instance, system, &properties))) return false;
        max_layers = std::min(properties.graphicsProperties.maxLayerCount, 128u);
        max_width = properties.graphicsProperties.maxSwapchainImageWidth;
        max_height = properties.graphicsProperties.maxSwapchainImageHeight;
        if (max_layers < 2) return false;
        std::uint32_t count{};
        if (XR_FAILED(enumerate_formats(session, 0, &count, nullptr)) || !count || count > 1024) return false;
        std::vector<std::int64_t> formats(count);
        if (XR_FAILED(enumerate_formats(session, count, &count, formats.data()))) return false;
        for (auto candidate : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                               DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB}) {
            if (std::find(formats.begin(), formats.end(), candidate) != formats.end()) { format = candidate; break; }
        }
        if (format == DXGI_FORMAT_UNKNOWN) return false;
        const auto width = overlay_texture_width(eye_width);
        if (width > max_width || width / 2 > max_height) return false;
        XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        space_info.poseInReferenceSpace.orientation.w = 1;
        if (XR_FAILED(create_space(session, &space_info, &space))) return false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) return false;
        if (device11) {
            ComPtr<ID3D11DeviceContext> immediate;
            device11->GetImmediateContext(&immediate);
            if (!immediate || FAILED(immediate.As(&context11))) return false;
            immediate.As(&multithread11);
            ComPtr<ID3D11Device5> device5;
            if (FAILED(device11.As(&device5)) || FAILED(device5->CreateFence(
                0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence11)))) return false;
        } else if (FAILED(device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence12)))) {
            return false;
        }
        if (!create_surface(number, width, width / 2)) return false;
        initialized = true;
        return true;
    }

    // DCS Control (0042): upload_gated inside the session's runtime-entry
    // gate, skipped while another thread is inside the runtime (this runs
    // under the overlay's lock, so it must never wait for the gate: the
    // presenter takes that lock while it holds the gate).
    bool upload(Surface& surface, const std::vector<std::uint32_t>& pixels) {
        if (!runtime_gate) return upload_gated(surface, pixels);
        bool uploaded = false;
        if (!runtime_gate([&] { uploaded = upload_gated(surface, pixels); })) return false;
        return uploaded;
    }

    // DCS Control (0045): see `presenting`.
    bool runtime_presenting() const noexcept {
        return presenting.load(std::memory_order_acquire) != 0;
    }

    // Uploads one image of `surface`. A failure disables only that surface.
    bool upload_gated(Surface& surface, const std::vector<std::uint32_t>& pixels) {
        if (surface.failed || !surface.ready) return false;
        if (pixels.size() != static_cast<std::size_t>(surface.width) * surface.height) return false;
        // DCS Control (0045): checked before each runtime call; a skipped
        // step keeps what is done (acquired, waited) for the next try.
        if (runtime_presenting()) return false;
        if (!surface.acquired) {
            XrSwapchainImageAcquireInfo info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            if (XR_FAILED(acquire(surface.swapchain, &info, &surface.index))) { surface.failed = true; return false; }
            surface.acquired = true;
            surface.waited = false;
        }
        if (surface.index >= surface.images.size()) { surface.failed = true; return false; }
        if (!surface.waited) {
            if (runtime_presenting()) return false; // DCS Control (0045)
            XrSwapchainImageWaitInfo info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            info.timeout = 0;
            const auto result = wait(surface.swapchain, &info);
            // XR_TIMEOUT_EXPIRED is positive, but does NOT grant ownership.
            if (result == XR_TIMEOUT_EXPIRED) return false;
            if (result != XR_SUCCESS) { surface.failed = true; return false; }
            surface.waited = true;
        }
        auto& image = surface.images[surface.index];
        const auto completed = fence12 ? fence12->GetCompletedValue() : fence11->GetCompletedValue();
        if (completed == UINT64_MAX) { surface.failed = true; return false; }
        if (completed < image.fence_value) return false;
        if (runtime_presenting()) return false; // DCS Control (0045): copy and release
        const auto width = surface.width, height = surface.height;
        HRESULT result = S_OK;
        const auto value = next_fence++;
        if (device11) {
            // Runs on the same application end-frame thread as bridge capture,
            // never from the asynchronous presenter. No context state changes.
            if (multithread11) multithread11->Enter();
            context11->UpdateSubresource(image.texture11.Get(), 0, nullptr, pixels.data(), width * 4, 0);
            result = context11->Signal(fence11.Get(), value);
            context11->Flush();
            if (multithread11) multithread11->Leave();
        } else {
            if (FAILED(image.allocator->Reset()) || FAILED(image.list->Reset(image.allocator.Get(), nullptr))) {
                surface.failed = true; return false;
            }
            void* mapped{};
            const D3D12_RANGE empty{};
            if (FAILED(image.upload->Map(0, &empty, &mapped))) { surface.failed = true; return false; }
            for (std::uint32_t row = 0; row < height; ++row)
                std::memcpy(static_cast<std::uint8_t*>(mapped) + image.footprint.Offset +
                    static_cast<std::size_t>(row) * image.footprint.Footprint.RowPitch,
                    pixels.data() + static_cast<std::size_t>(row) * width, width * 4);
            image.upload->Unmap(0, nullptr);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = image.texture12.Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            image.list->ResourceBarrier(1, &barrier);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = image.upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = image.footprint;
            destination.pResource = image.texture12.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            image.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            image.list->ResourceBarrier(1, &barrier);
            if (FAILED(image.list->Close())) { surface.failed = true; return false; }
            ID3D12CommandList* lists[]{image.list.Get()};
            queue12->ExecuteCommandLists(1, lists);
            result = queue12->Signal(fence12.Get(), value);
        }
        if (FAILED(result)) { surface.failed = true; return false; }
        last_fence = image.fence_value = value;
        XrSwapchainImageReleaseInfo info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (XR_FAILED(release(surface.swapchain, &info))) { surface.failed = true; return false; }
        surface.acquired = surface.waited = false;
        surface.image_valid = true;
        return true;
    }

    bool bgra() const noexcept {
        return format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    }

    // Cheeky's status block, opened lazily and retried once a second while absent.
    void read_status(DiagnosticInputs& inputs) noexcept {
        const auto tick = GetTickCount64();
        if (!status_view && tick >= next_status_open_ms) {
            next_status_open_ms = tick + 1000;
            const auto name = L"Local\\DcsVrControlStatus-" + std::to_wstring(GetCurrentProcessId());
            status_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
            if (status_mapping) {
                status_view = static_cast<const DcsVrStatusV1*>(
                    MapViewOfFile(status_mapping, FILE_MAP_READ, 0, 0, sizeof(DcsVrStatusV1)));
                if (!status_view) { CloseHandle(status_mapping); status_mapping = nullptr; }
            }
        }
        if (!status_view) {
            // DCS Control (0273): the profiles without the focus adapter run
            // Cheeky's original build, which publishes no block.
            inputs.dlss5_loaded = GetModuleHandleW(L"CheekyFoveatedDLSSRuntime.dll") != nullptr &&
                GetModuleHandleW(L"nvngx_dlssnr.dll") != nullptr;
            return;
        }
        inputs.cheeky_present = load_dcsvr_status(*status_view, inputs.cheeky);
        inputs.cheeky_fresh = inputs.cheeky_present && inputs.cheeky.publish_tick_ms <= tick &&
            tick - inputs.cheeky.publish_tick_ms <= kDcsVrStatusStaleMs;
    }

    void read_pupil(DiagnosticInputs& inputs) {
        inputs.pupil_hotkey = pupil_hotkey;
        inputs.depth_hotkey = depth_hotkey;
        if (!pupil_status) {
            const auto tick = GetTickCount64();
            if (tick < next_pupil_lookup_ms) return;
            next_pupil_lookup_ms = tick + 2000;
            pupil_status = lookup_export<EngineStatusFn>(
                L"XR_APILAYER_DCSVR_pupil_shift.dll", "PupilShift_Status", pupil_module);
            if (!pupil_status) return;
        }
        inputs.pupil = {true, pupil_status()};
        // DCS Control (0018): a layer without PupilShift_Ipd() keeps the 0017 line.
        if (!pupil_ipd) {
            const auto tick = GetTickCount64();
            if (tick < next_ipd_lookup_ms) return;
            next_ipd_lookup_ms = tick + 2000;
            pupil_ipd = lookup_export<EngineStatusFn>(
                L"XR_APILAYER_DCSVR_pupil_shift.dll", "PupilShift_Ipd", pupil_ipd_module);
            if (!pupil_ipd) return;
        }
        inputs.ipd = {true, pupil_ipd()};
    }

    // DCS Control (0023): Far depth, exported by the bundled Quad Views.
    void read_far_depth(DiagnosticInputs& inputs) {
        if (!far_depth_status) {
            const auto tick = GetTickCount64();
            if (tick < next_far_depth_lookup_ms) return;
            next_far_depth_lookup_ms = tick + 2000;
            // 0024: the extended status first; an older Quad Views has only the first one.
            far_depth_status = lookup_export<EngineStatusFn>(
                L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "DcsVr_QuadViewsDisparityStatus2", far_depth_module);
            far_depth_extended = far_depth_status != nullptr;
            if (!far_depth_status) far_depth_status = lookup_export<EngineStatusFn>(
                L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "DcsVr_QuadViewsDisparityStatus", far_depth_module);
            if (!far_depth_status) return;
        }
        inputs.far_depth_hotkey = far_depth_hotkey;
        // The first export returns 32 bits; only the extended one fills the upper half.
        const auto bits = far_depth_status();
        inputs.far_depth = {true, far_depth_extended ? bits : (bits & 0xFFFFFFFFULL), far_depth_extended};
    }

    // DCS Control (0018): the bundled Quad Views' periphery stability pass.
    void read_periphery(DiagnosticInputs& inputs) {
        if (!periphery_status) {
            const auto tick = GetTickCount64();
            if (tick < next_periphery_lookup_ms) return;
            next_periphery_lookup_ms = tick + 2000;
            periphery_status = lookup_export<EngineStatusFn>(
                L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "DcsVr_QuadViewsPeripheryStatus", periphery_module);
            if (!periphery_status) return;
        }
        const auto bits = periphery_status();
        const auto tick = GetTickCount64();
        const auto counter = static_cast<unsigned>((bits >> 48) & 0xFFU);
        if (counter != periphery_counter) { periphery_counter = counter; periphery_moved_ms = tick; }
        inputs.periphery = {true, bits, (bits & kPeripheryValid) != 0 && tick - periphery_moved_ms > 2000};
    }

    // DCS Control (0025): an older DcsQvCull.dll has no such export; the line is then left out.
    void read_dual_camera(DiagnosticInputs& inputs) {
        if (!dual_camera_status) {
            const auto tick = GetTickCount64();
            if (tick < next_dual_camera_lookup_ms) return;
            next_dual_camera_lookup_ms = tick + 2000;
            dual_camera_status = lookup_export<EngineStatusFn>(
                L"DcsQvCull.dll", "DcsQvCull_DualCameraStatus", dual_camera_module);
            if (!dual_camera_status) return;
        }
        inputs.dual_camera = {true, dual_camera_status()};
    }

    void read_engine(DiagnosticInputs& inputs) {
        inputs.engine_hotkey = engine_hotkey;
        if (!engine_status) {
            const auto tick = GetTickCount64();
            if (tick < next_engine_lookup_ms) return;
            next_engine_lookup_ms = tick + 2000;
            engine_status = lookup_export<EngineStatusFn>(
                L"DcsQvCull.dll", "DcsQvCull_Status", engine_module);
            if (!engine_status) return;
        }
        inputs.engine = {true, engine_status()};
    }

    // DCS Control (0229): what turned itself off. An older DcsQvCull.dll has
    // neither export; the Engine line then keeps its own count.
    void read_engine_off(DiagnosticInputs& inputs) {
        const auto tick = GetTickCount64();
        if (!engine_off_status) {
            if (tick < next_engine_off_lookup_ms) return;
            next_engine_off_lookup_ms = tick + 2000;
            engine_off_status = lookup_export<EngineStatusFn>(
                L"DcsQvCull.dll", "DcsQvCull_OffParts", engine_off_module);
            if (!engine_off_status) return;
            using NameFn = const char*(__cdecl*)(unsigned);
            const auto name = reinterpret_cast<NameFn>(GetProcAddress(engine_off_module, "DcsQvCull_OffPartName"));
            for (unsigned bit = 0; bit < 64; ++bit) {
                const char* text = name ? name(bit) : nullptr;
                engine_off_name_table[bit] = text ? std::string(text, strnlen(text, 64)) : std::string();
            }
            next_engine_off_read_ms = 0;
        }
        if (tick >= next_engine_off_read_ms) {
            next_engine_off_read_ms = tick + 1000;
            engine_off_bits = engine_off_status();
            engine_off_tracker.update(engine_off_bits, tick);
        }
        inputs.engine_off.known = true;
        inputs.engine_off.off = engine_off_names_of(engine_off_bits);
        inputs.engine_off.message = engine_off_names_of(engine_off_tracker.message(tick));
    }
    std::vector<std::string> engine_off_names_of(std::uint64_t bits) const {
        return bits ? xrfg::engine_off_names(bits, engine_off_name_table) : std::vector<std::string>{};
    }

    // 0243. A diagnostic VIEW marker only. Never remove game pixels. Keep the
    // source transform in a bounded ring even when the overlay refresh is idle.
    void sample_probe(const XrFrameEndInfo* info) {
        const auto p = helmet_view::first(info);
        if (!p || info->displayTime <= 0 || disabled || probe->refused) return;
        const auto extent = p->views[1].subImage.imageRect.extent;
        if (extent.width <= 0 || extent.height <= 0) return;
        auto& m = *probe;
        XrSpaceLocation base{XR_TYPE_SPACE_LOCATION};
        unsigned miss=1; // runtime gate did not enter
        auto sample = [&] {
            if (runtime_presenting()) { miss=2; return; }
            miss=3;
            if (!initialize(static_cast<unsigned>(extent.width))) return;
            if (!m.locate && !load(get,instance,"xrLocateSpace",m.locate)) return;
            if (m.locate(p->space,space,info->displayTime,&base) != XR_SUCCESS) {
                base.locationFlags=0;
                miss=4;
            } else {
                constexpr auto both=XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                miss=(base.locationFlags & both)==both && helmet_view::valid(base.pose) ? 0u : 5u;
            }
            if (!m.cross.image_valid && !m.cross.failed && create_surface(m.cross,64,64)) {
                m.cross.quad.eyeVisibility = XR_EYE_VISIBILITY_RIGHT;
                std::vector<std::uint32_t> pixels(64*64);
                for (unsigned i=8; i<56; ++i) {
                    for (unsigned j=31; j<=32; ++j) pixels[i*64+j]=pixels[j*64+i]=0xffffffffu;
                }
                upload_gated(m.cross,pixels);
            }
        };
        if (runtime_gate) runtime_gate(sample); else sample();
        m.samples.remember(*p,base,info->displayTime);
        if (miss && pose_drift::enabled())
            bridge_flight_logger().event(BridgeFlightOperation::pose_drift,18,info->displayTime,miss,0);
    }

    // DCS Control (0140): the refresh in three steps, so the presenter's
    // end_frame (which takes this lock for every generated and repeated frame)
    // never waits for file reads, status exports or rasterisation. The lock is
    // held to take the frame and decide on a refresh, to read and publish the
    // state end_frame shares (positions, placements, surfaces, counters), and
    // to upload. Everything else runs without it on the application's
    // end-frame thread, which the session's GPU lock makes the only caller:
    // the status lookups (modules, mappings, retry times) are its own.
    // Returns true when a refresh is due.
    bool application_frame_begin(const XrFrameEndInfo* info, std::int64_t now) {
        if (!info || info->type != XR_TYPE_FRAME_END_INFO) return false;
        application_counter.submitted(now, false);
        // Every frame, so a short press is not missed between refreshes.
        // DCS Control (0227): or its joystick button.
        // Or a press handed over (dcsvr_flight_keys.h), under the same rule.
        const bool panel_pressed = panel_presses.Take();
        if (hotkey.set() && (toggle.poll(key_down(hotkey, hotkey_joystick), for_dcs(hotkey)) ||
                (panel_pressed && toggle.press(for_dcs(hotkey))))) {
            next_refresh = now;
            engine_off_tracker.panel_toggled(); // 0229: shown or hidden, the message starts over
            next_engine_off_read_ms = 0;        // and the parts are read at the next refresh
            panel_presses.Switched(toggle.visible() ? dcsvr_flight_keys::kOn : dcsvr_flight_keys::kOff);
        }
        panel_presses.Tell(toggle.visible() ? dcsvr_flight_keys::kOn : dcsvr_flight_keys::kOff);
        // DCS Control (0228): the frame generation key, on its press.
        if (fg_handler && fg_hotkey.set()) {
            const bool down = key_down(fg_hotkey, fg_joystick);
            const bool handed = fg_presses.Take(); // without the keyboard
            const bool pressed = (down && !fg_was_down) || handed;
            fg_was_down = down;
            if (pressed && for_dcs(fg_hotkey)) {
                try {
                    helmet_flash = false;
                    const FgMode mode = fg_handler();
                    if (mode != FgMode::none) fg_presses.Switched(static_cast<std::uint32_t>(mode) - 1); // kFgNative on
                    flash_text = fg_mode_label(mode);
                    flash_until = now + 2'500'000'000LL;
                    next_refresh = now;
                } catch (...) {}
            }
        }
        if (helmet_handler && helmet_hotkey.set()) {
            const bool down = key_down(helmet_hotkey, helmet_joystick);
            const bool pressed = down && !helmet_was_down;
            helmet_was_down = down;
            if (pressed && for_dcs(helmet_hotkey)) {
                try {
                    helmet_flash = true;
                    unsigned request = 0;
                    if (probe) {
                        request = helmet_view::advance(probe->step);
                        probe->submitted = false;
                        probe->samples = {};
                        probe->held = {};
                        ++probe->epoch;
                    }
                    flash_text = helmet_handler(true,request);
                    flash_until = now + 2'500'000'000LL;
                    next_refresh = now;
                } catch (...) {}
            }
        }
        // Its line gone: drawn again (or taken away) at once.
        if (flash_until != 0 && now >= flash_until) {
            flash_until = 0;
            flash_text.clear();
            next_refresh = now;
        }
        // Up from hidden: the panel's image is from before.
        const bool panel_on = panel_shown(now);
        if (panel_on && !panel_was_shown) panel.image_valid = false;
        panel_was_shown = panel_on;
        if (probe && probe->step == 2) sample_probe(info);
        if (now < next_refresh) {
            send_unsent(now);
            return false;
        }
        if (helmet_flash && flashing(now)) {
            try {
                flash_text = helmet_handler(false,0);
                if (probe && probe->step == 2)
                    flash_text = (probe->submitted ? "Marker + " : "Marker n/a + ") + flash_text;
            } catch (...) {}
        }
        next_refresh = now + 250'000'000;
        return true;
    }

    // What a refresh reads from the files and the submitted layers (no lock).
    struct RefreshInputs {
        FpsOverlayPosition position{FpsOverlayPosition::upper_right};
        FpsOverlayPosition panel_position{FpsOverlayPosition::off};
        float left = -1, right = 1, down = -1, up = 1;
        std::uint32_t eye_width = 0;
    };
    // What the locked middle step hands the unlocked drawing step.
    struct RefreshDraw {
        bool counter{}, panel{}, bgra{};
        // DCS Control (0228): the key's line; flash_only: the panel is hidden,
        // so that line alone, in a strip of the panel (0232: drawn only then).
        std::string flash;
        bool flash_only{};
        std::uint32_t number_width{}, number_height{}, panel_width{}, panel_height{};
        FpsSnapshot snapshot{};
        DiagnosticInputs inputs;
    };

    // `ini` and `info` only (both stay as they are while the call runs);
    // `panel_on` and `stopped` are the locked step's toggle.visible() and
    // disabled, as the bounds were skipped before when nothing was drawn.
    RefreshInputs read_refresh_inputs(const XrFrameEndInfo* info, bool panel_on, bool stopped) const {
        RefreshInputs read;
        // DCS Control (0149): the live ini watcher's last reading where there
        // is one (read off this thread, only when the file changed: a change
        // lands up to one watcher poll, 250 ms, later than a direct read);
        // the file itself otherwise. The same reads either way
        // (read_overlay_ini_values).
        OverlayIniValues values;
        const OverlayIniSource source = ini_source.load(std::memory_order_acquire);
        if (source == nullptr || !source(values)) {
            values = {};
            read_overlay_ini_values(ini, values, false);
        }
        const std::array<wchar_t, 32>& setting = values.position;
        std::string value;
        for (wchar_t c : setting) { if (!c) break; value += c < 128 ? static_cast<char>(c) : '?'; }
        read.position = parse_overlay_position(value);
        // DCS Control (0076): read with the counter's position, so a change
        // in the file moves the panel within a refresh.
        const std::array<wchar_t, 32>& panel_setting = values.panel_position;
        std::string panel_value;
        for (wchar_t c : panel_setting) { if (!c) break; panel_value += c < 128 ? static_cast<char>(c) : '?'; }
        read.panel_position = parse_overlay_position(panel_value);
        const bool counter_on = read.position != FpsOverlayPosition::off;
        if ((!counter_on && !panel_on) || stopped || !info->layerCount || !info->layers) return read;
        float left = -1, right = 1, down = -1, up = 1;
        std::uint32_t eye_width = 0;
        // Foveated layers (`[ofxr] foveated_layers`, read with the position):
        // two projection layers, a periphery layer and a narrow focus layer
        // that follows the gaze. The minimum width and the FOV intersection
        // over both would size the counter by the periphery's few pixels and
        // place it inside the focus area. Only the projection layer whose
        // views are widest (the mean of tan(right) - tan(left); the first of
        // equals: the rule of openxr_layer.cpp's foveated_periphery_layer)
        // sizes and bounds them. With one projection layer that is the layer
        // itself. Off: every projection layer, as before.
        // DCS Control (0149): from the source's reading, or read now as before.
        const bool foveated_layers = values.foveated_layers >= 0
            ? values.foveated_layers != 0
            : GetPrivateProfileIntW(L"ofxr", L"foveated_layers", 0, ini.c_str()) != 0;
        std::uint32_t periphery_layer = info->layerCount;
        if (foveated_layers) {
            float widest_span = -1.0F;
            for (std::uint32_t i = 0; i < info->layerCount; ++i) {
                const auto* layer = info->layers[i];
                if (!layer || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
                const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
                if (!projection->views || projection->viewCount > 16) continue;
                float span = 0.0F;
                std::uint32_t counted = 0;
                for (std::uint32_t v = 0; v < projection->viewCount; ++v) {
                    const float view_left = std::tan(projection->views[v].fov.angleLeft);
                    const float view_right = std::tan(projection->views[v].fov.angleRight);
                    if (std::isfinite(view_left) && std::isfinite(view_right) && view_right > view_left) {
                        span += view_right - view_left;
                        ++counted;
                    }
                }
                span = counted != 0 ? span / static_cast<float>(counted) : 0.0F;
                if (span > widest_span) {
                    widest_span = span;
                    periphery_layer = i;
                }
            }
        }
        for (std::uint32_t i = 0; i < info->layerCount; ++i) {
            const auto* layer = info->layers[i];
            if (!layer || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
            if (foveated_layers && i != periphery_layer) continue;
            const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
            if (!projection->views || projection->viewCount > 16) continue;
            // DCS Control (0077): a quad-views layer that reaches this layer
            // whole (the runtime's own quad views: no Quad Views layer above
            // to compose it) has the eyes' full views first and the two
            // focus views after them. Those are narrow and follow the gaze:
            // bounding the placement by them put the counter and the panel
            // inside the focus area, smaller and always just above where the
            // pilot looked (GitHub #22). Only the eyes' views bound it.
            const std::uint32_t placement_views = projection->viewCount == 4 ? 2 : projection->viewCount;
            for (std::uint32_t v = 0; v < projection->viewCount; ++v) {
                const auto& view = projection->views[v];
                if (view.subImage.imageRect.extent.width <= 0) continue;
                const auto w = static_cast<std::uint32_t>(view.subImage.imageRect.extent.width);
                eye_width = eye_width ? std::min(eye_width, w) : w;
                if (v >= placement_views) continue;
                // The quad uses physical visible bounds, not the source image's
                // vertical storage direction. Never reorder the submitted FOV.
                const float down_angle = std::min(view.fov.angleDown, view.fov.angleUp);
                const float up_angle = std::max(view.fov.angleDown, view.fov.angleUp);
                if (std::isfinite(view.fov.angleLeft) && std::isfinite(view.fov.angleRight) &&
                    std::isfinite(view.fov.angleDown) && std::isfinite(view.fov.angleUp) &&
                    view.fov.angleLeft < 0 && view.fov.angleRight > 0 &&
                    down_angle < 0 && up_angle > 0 &&
                    down_angle > -1.57079632679489661923F && up_angle < 1.57079632679489661923F) {
                    left = std::max(left, std::tan(view.fov.angleLeft));
                    right = std::min(right, std::tan(view.fov.angleRight));
                    down = std::max(down, std::tan(down_angle));
                    up = std::min(up, std::tan(up_angle));
                }
            }
        }
        read.left = left; read.right = right; read.down = down; read.up = up;
        read.eye_width = eye_width;
        return read;
    }

    // Under the lock: publish what was read, place, create the surfaces and
    // take what drawing needs. False: nothing to draw this refresh.
    bool refresh_place(const RefreshInputs& read, std::int64_t now, RefreshDraw& draw) {
        position = read.position;
        panel_position = read.panel_position;
        const bool counter_on = position != FpsOverlayPosition::off;
        const bool panel_on = panel_shown(now); // DCS Control (0228): or the key's line
        if (!counter_on) number.image_valid = false; // its number is old when it comes back
        if ((!counter_on && !panel_on) || disabled || !read.eye_width) return false;
        const float left = read.left, right = read.right, down = read.down, up = read.up;
        if (counter_on) {
            placement = overlay_placement(position, left, right, down, up);
            placement_valid = true;
        }
        panel_placement = diagnostic_panel_placement(
            panel_position != FpsOverlayPosition::off ? panel_position : position, left, right, down, up);
        if (!initialize(read.eye_width)) return false;
        // A quad layer in front of the view, which the runtime composites in
        // the order the layer list gives. An application that submits its own
        // layer over the whole view - a HUD, a menu, a loading or fade overlay
        // - is composited on top of this one and hides the counter until the
        // head turns enough to move it off. Reproduced in Callisto Protocol,
        // and reported as the counter vanishing, so rule it out before
        // suspecting the upload path.
        draw.snapshot = counter.snapshot(now);
        if (delivery) {
            if (const auto received = delivery->delivered_fps(now)) {
                draw.snapshot.submitted_fps = delivered_new_images(*received, draw.snapshot);
            }
        }
        draw.bgra = bgra();
        draw.counter = counter_on;
        draw.number_width = number.width;
        draw.number_height = number.height;
        draw.panel = panel_on && create_surface(panel, kDiagnosticPanelWidth, kDiagnosticPanelHeight);
        if (draw.panel && flashing(now)) { // DCS Control (0228)
            draw.flash = flash_text;
            draw.flash_only = !toggle.visible();
        }
        if (draw.panel) {
            draw.panel_width = panel.width;
            draw.panel_height = panel.height;
            auto& inputs = draw.inputs;
            inputs.output_fps = draw.snapshot.submitted_fps;
            inputs.app_fps = application_counter.snapshot(now).submitted_fps;
            inputs.generating = draw.snapshot.active;
            inputs.generation = generation;
            inputs.hotkey = hotkey;
            inputs.show_vram = show_vram;
            inputs.vram = vram;
        }
        return draw.counter || draw.panel;
    }

    // Under the lock again: the quads and the uploads (try-only at the
    // runtime gate, 0042). A suspend in the meantime drops the refresh.
    void refresh_upload(const RefreshDraw& draw, std::int64_t now, std::vector<std::uint32_t>&& number_pixels,
        std::vector<std::uint32_t>&& panel_pixels) {
        unsent = {};
        if (disabled) return;
        if (draw.counter && position != FpsOverlayPosition::off) {
            number.quad.pose.position = {placement.x, placement.y, placement.z};
            number.quad.size = {placement.width, placement.height};
            unsent.number = std::move(number_pixels);
        }
        if (draw.panel && panel.ready) {
            unsent.panel = std::move(panel_pixels);
            unsent.panel_line = draw.flash_only;
        }
        send_unsent(now);
    }

    void send_unsent(std::int64_t now) {
        if (disabled || number.failed || position == FpsOverlayPosition::off) unsent.number = {};
        if (disabled || panel.failed || !panel_shown(now)) unsent.panel = {};
        if (!unsent.number.empty() && upload(number, unsent.number)) unsent.number = {};
        // The panel's quad changes with its image, never before it.
        if (!unsent.panel.empty() && upload(panel, unsent.panel)) {
            unsent.panel = {};
            panel_image_line = unsent.panel_line;
            // DCS Control (0228): the key's line alone shows the image's first
            // strip, the edge nearest the counter where the whole panel has it.
            const float full_height = panel_placement.height;
            const std::uint32_t rows = panel_image_line
                ? std::min<std::uint32_t>(kDiagnosticPanelFlashHeight, panel.height) : panel.height;
            const float height = panel.height ? full_height * static_cast<float>(rows) / static_cast<float>(panel.height) : full_height;
            const FpsOverlayPosition corner = panel_position != FpsOverlayPosition::off ? panel_position : position;
            const bool on_top = corner != FpsOverlayPosition::lower_left && corner != FpsOverlayPosition::lower_right;
            const float shift = (full_height - height) * 0.5f;
            panel.quad.pose.position = {panel_placement.x, panel_placement.y + (on_top ? shift : -shift), panel_placement.z};
            panel.quad.size = {panel_placement.width, height};
            panel.quad.subImage.imageRect.extent.height = static_cast<std::int32_t>(rows);
        }
    }
};

void set_overlay_keys_for_tests(bool (*down)(const DiagnosticHotkey&)) noexcept {
    keys_for_tests.store(down, std::memory_order_relaxed);
}

// DCS Control (0149): the reads read_refresh_inputs made itself before.
void read_overlay_ini_values(
    const std::filesystem::path& ini, OverlayIniValues& values, bool foveated_layers) noexcept {
    GetPrivateProfileStringW(L"overlay", L"position", L"upper_right",
        values.position.data(), static_cast<DWORD>(values.position.size()), ini.c_str());
    GetPrivateProfileStringW(L"overlay", L"panel_position", L"off",
        values.panel_position.data(), static_cast<DWORD>(values.panel_position.size()), ini.c_str());
    if (foveated_layers) {
        values.foveated_layers =
            GetPrivateProfileIntW(L"ofxr", L"foveated_layers", 0, ini.c_str()) != 0 ? 1 : 0;
    }
}

OpenXrFpsOverlay::OpenXrFpsOverlay(XrInstance instance, XrSession session, XrSystemId system,
    PFN_xrGetInstanceProcAddr get_proc, PFN_xrEndFrame end_frame,
    ID3D12Device* device12, ID3D12CommandQueue* queue12,
    ID3D11Device* device11, const std::filesystem::path& ini,
    SteamVrDelivery* delivery) : impl_(std::make_unique<Impl>()) {
    impl_->instance = instance; impl_->session = session; impl_->system = system;
    impl_->get = get_proc; impl_->downstream_end = end_frame;
    impl_->device12 = device12; impl_->queue12 = queue12; impl_->device11 = device11;
    impl_->ini = ini;
    impl_->delivery = delivery;
    if (!parse_diagnostic_hotkey(environment("DCSVR_DIAG_HOTKEY"), impl_->hotkey)) impl_->hotkey = {};
    if (!parse_diagnostic_hotkey(environment("DCSVR_ENGINE_HOTKEY"), impl_->engine_hotkey)) impl_->engine_hotkey = {};
    if (!parse_diagnostic_hotkey(environment("DCSVR_PUPIL_HOTKEY"), impl_->pupil_hotkey)) impl_->pupil_hotkey = {};
    if (!parse_diagnostic_hotkey(environment("DCSVR_DEPTH_HOTKEY"), impl_->depth_hotkey)) impl_->depth_hotkey = {};
    if (!parse_diagnostic_hotkey(environment("DCSVR_FARDEPTH_HOTKEY"), impl_->far_depth_hotkey)) impl_->far_depth_hotkey = {};
    impl_->toggle = DiagnosticToggle(environment("DCSVR_DIAG_OVERLAY") == "1");
    if (impl_->hotkey.set()) (void)impl_->panel_presses.Start(dcsvr_flight_keys::kPanel); // DCS Control
    // DCS Control (0228): the frame generation key (read once a handler is set).
    if (!parse_diagnostic_hotkey(environment("DCSVR_FG_HOTKEY"), impl_->fg_hotkey)) impl_->fg_hotkey = {};
    auto key = environment("DCSVR_HELMET_HOTKEY");
    const bool cycle = key.starts_with("probe:");
    const bool fixed_marker = key == "marker";
    if (cycle) key.erase(0,6);
    if (!parse_diagnostic_hotkey(key, impl_->helmet_hotkey)) impl_->helmet_hotkey = {};
    if (fixed_marker || (cycle && impl_->helmet_hotkey.set())) {
        impl_->probe = std::make_unique<Impl::Probe>();
        if (fixed_marker) impl_->probe->step = 2;
    }
    // DCS Control (0227): a joystick button for the panel's key.
    try {
        auto joysticks = std::make_unique<JoystickButtons>();
        if (impl_->hotkey.joystick())
            impl_->hotkey_joystick = joysticks->watch(impl_->hotkey.joy_vendor, impl_->hotkey.joy_product, impl_->hotkey.joy_button);
        if (impl_->fg_hotkey.joystick()) // DCS Control (0228)
            impl_->fg_joystick = joysticks->watch(impl_->fg_hotkey.joy_vendor, impl_->fg_hotkey.joy_product, impl_->fg_hotkey.joy_button);
        if (impl_->helmet_hotkey.joystick()) // DCS Control (0242)
            impl_->helmet_joystick = joysticks->watch(impl_->helmet_hotkey.joy_vendor, impl_->helmet_hotkey.joy_product, impl_->helmet_hotkey.joy_button);
        if (joysticks->start()) impl_->joysticks = std::move(joysticks);
    } catch (...) {}
}
OpenXrFpsOverlay::~OpenXrFpsOverlay() = default;

void OpenXrFpsOverlay::set_runtime_gate(RuntimeGate gate) noexcept {
    try { std::scoped_lock lock(impl_->mutex); impl_->runtime_gate = std::move(gate); }
    catch (...) {}
}

// DCS Control (0149).
void OpenXrFpsOverlay::set_ini_source(OverlayIniSource source) noexcept {
    impl_->ini_source.store(source, std::memory_order_release);
}

// DCS Control (0140): see Impl::application_frame_begin. The lock is not held
// for the file reads, the status exports or the rasterisation.
void OpenXrFpsOverlay::application_frame(const XrFrameEndInfo* info) noexcept {
    try {
        auto& impl = *impl_;
        const auto now = now_ns();
        bool panel_on = false, stopped = false;
        {
            std::scoped_lock lock(impl.mutex);
            if (!impl.application_frame_begin(info, now)) return;
            panel_on = impl.panel_shown(now); // DCS Control (0228)
            stopped = impl.disabled;
        }
        const auto read = impl.read_refresh_inputs(info, panel_on, stopped);
        Impl::RefreshDraw draw;
        {
            std::scoped_lock lock(impl.mutex);
            if (!impl.refresh_place(read, now, draw)) return;
        }
        std::vector<std::uint32_t> number_pixels, panel_pixels;
        if (draw.counter) {
            number_pixels = rasterize_fps_overlay(draw.number_width, draw.number_height, draw.snapshot, draw.bgra);
        }
        if (draw.panel) {
            // The status exports: their lookups are this thread's own (see above).
            impl.read_status(draw.inputs);
            impl.read_engine(draw.inputs);
            // 0229: not while only the frame generation key's line shows (0228): a part announced
            // there would start its 10 s unseen and never be named.
            if (!draw.flash_only) impl.read_engine_off(draw.inputs);
            impl.read_dual_camera(draw.inputs);
            impl.read_pupil(draw.inputs);
            impl.read_periphery(draw.inputs);
            impl.read_far_depth(draw.inputs);
            // DCS Control (0228): the key's line alone while the panel is hidden;
            // 0232: never inserted into the visible panel (its Framegen line names the mode).
            const std::vector<DiagnosticLine> lines = diagnostic_panel_lines(draw.inputs, draw.flash, !draw.flash_only);
            panel_pixels = rasterize_diagnostic_panel(draw.panel_width, draw.panel_height, lines, draw.bgra);
        }
        std::scoped_lock lock(impl.mutex);
        impl.refresh_upload(draw, now, std::move(number_pixels), std::move(panel_pixels));
    } catch (...) { /* Overlay is optional: never fail the game's frame. */ }
}
void OpenXrFpsOverlay::set_generation_status(const GenerationStatus& status) noexcept {
    std::scoped_lock lock(impl_->mutex);
    impl_->generation = status;
    // DCS Control: the mode as it is, by the key or not. Just after a press it can still be the one before for a few
    // frames: what the press made it is told apart (Switched).
    if (status.known && (status.enabled || status.native))
        impl_->fg_presses.Tell(static_cast<std::uint32_t>(
            current_fg_mode(status.native, status.adaptive, status.multiplier)) - 1);
}
void OpenXrFpsOverlay::set_vram_status(const VramStatus& status, bool show) noexcept {
    std::scoped_lock lock(impl_->mutex);
    impl_->vram = status;
    impl_->show_vram = show;
}
// DCS Control (0228).
void OpenXrFpsOverlay::set_fg_mode_key_handler(FgModeKeyHandler handler) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        impl_->fg_handler = std::move(handler);
        // DCS Control: taken only where the key would be read too.
        if (impl_->fg_handler && impl_->fg_hotkey.set()) (void)impl_->fg_presses.Start(dcsvr_flight_keys::kFrameGen);
        else impl_->fg_presses.Stop();
    } catch (...) {}
}
bool OpenXrFpsOverlay::set_helmet_key_handler(HelmetKeyHandler handler) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        if (!impl_->helmet_hotkey.set()) return false;
        impl_->helmet_handler = std::move(handler);
        return true;
    } catch (...) { return false; }
}
bool OpenXrFpsOverlay::diagnostic_visible() const noexcept {
    std::scoped_lock lock(impl_->mutex);
    return impl_->toggle.visible();
}
void OpenXrFpsOverlay::reset_metrics() noexcept {
    std::scoped_lock lock(impl_->mutex);
    impl_->counter.reset();
    impl_->application_counter.reset();
    impl_->number.image_valid = false;
    impl_->panel.image_valid = false;
    impl_->unsent = {};
    impl_->next_refresh = 0;
    impl_->placement_valid = false;
}

void OpenXrFpsOverlay::suspend() noexcept {
    std::scoped_lock lock(impl_->mutex);
    impl_->disabled = true;
    if (impl_->probe) {
        impl_->probe->held = {};
        ++impl_->probe->epoch;
    }
    impl_->number.image_valid = false;
    impl_->panel.image_valid = false;
    impl_->counter.reset();
    impl_->application_counter.reset();
}

FpsSnapshot OpenXrFpsOverlay::metrics() const noexcept {
    std::scoped_lock lock(impl_->mutex);
    return impl_->counter.snapshot(now_ns());
}

std::optional<OverlayPlacement> OpenXrFpsOverlay::marker_placement() const noexcept {
    std::scoped_lock lock(impl_->mutex);
    if (impl_->disabled || impl_->number.failed || impl_->position == FpsOverlayPosition::off ||
        !impl_->placement_valid)
        return std::nullopt;
    return impl_->placement;
}

XrResult OpenXrFpsOverlay::end_frame(
    const XrFrameEndInfo* info, bool synthetic, bool new_content) {
    // DCS Control (0042): the frame is composed under the lock with copies of
    // the quads, and handed to the runtime without it: a runtime xrEndFrame
    // that blocks must not hold up the application's thread in
    // application_frame (which takes this lock under the session's GPU lock).
    std::unique_lock lock(impl_->mutex);
    std::array<const XrCompositionLayerBaseHeader*, 128> layers{};
    XrCompositionLayerQuad number_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad panel_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrFrameEndInfo composed{};
    const bool nonempty = info && info->type == XR_TYPE_FRAME_END_INFO && info->layers && info->layerCount;
    const XrFrameEndInfo* submitted = info;
    auto& impl = *impl_;
    const PFN_xrEndFrame downstream_end = impl.downstream_end;
    const XrSession session = impl.session;
    const bool usable = nonempty && impl.initialized && !impl.disabled;
    const bool add_number = usable && impl.number.image_valid && !impl.number.failed &&
        impl.position != FpsOverlayPosition::off;
    const bool add_panel = usable && impl.panel.ready && impl.panel.image_valid && !impl.panel.failed &&
        impl.panel_shown(now_ns()) && // DCS Control (0228)
        impl.panel_image_line != impl.toggle.visible(); // a hidden panel's image is not the key's line, nor the reverse
    std::uint32_t room = usable && info->layerCount < impl.max_layers ? impl.max_layers - info->layerCount : 0;
    XrCompositionLayerQuad cross;
    bool marker = false, fresh = false;
    std::uint64_t image_release = 0;
    const auto epoch = impl.probe ? impl.probe->epoch : 0;
    if (impl.probe && room > unsigned(add_number) + unsigned(add_panel) &&
        impl.probe->step == 2 && !impl.probe->refused &&
        impl.probe->cross.image_valid && !impl.probe->cross.failed) {
        cross = impl.probe->cross.quad;
        const auto& surface = impl.probe->cross;
        image_release = surface.images[surface.index].fence_value;
        fresh = impl.probe->samples.resolve(info,cross);
        marker = fresh || impl.probe->held.reuse(info,cross,image_release);
        if (!fresh && pose_drift::enabled())
            bridge_flight_logger().event(BridgeFlightOperation::pose_drift,19,info->displayTime,marker?1:0,0);
    }
    if (room && (add_number || add_panel || marker)) {
        std::copy_n(info->layers, info->layerCount, layers.begin());
        composed = *info; // Preserve every app layer, next chain and display time.
        composed.layers = layers.data();
        if (marker) { layers[composed.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cross); --room; }
        // The counter keeps its place; the panel goes on top when there is room for it.
        number_quad = impl.number.quad;
        panel_quad = impl.panel.quad;
        if (add_number && room) { layers[composed.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&number_quad); --room; }
        if (add_panel && room) { layers[composed.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&panel_quad); --room; }
        submitted = &composed;
    }
    // DCS Control (0045): uploads stay out of the runtime meanwhile. Said
    // before the lock is given up, or one could start in between.
    impl.presenting.fetch_add(1, std::memory_order_acq_rel);
    lock.unlock();
    const auto result = downstream_end(session, submitted);
    impl.presenting.fetch_sub(1, std::memory_order_acq_rel);
    if (impl.probe) {
        std::scoped_lock update(impl.mutex);
        if (impl.probe->epoch == epoch) {
            impl.probe->submitted = marker && result == XR_SUCCESS;
            if (fresh && result == XR_SUCCESS) impl.probe->held.accept(info,cross,image_release);
            else if (!marker) impl.probe->held = {};
        }
        // A failed xrEndFrame cannot be retried under the same xrBeginFrame.
        if (marker && XR_FAILED(result)) impl.probe->refused = true;
    }
    if (result == XR_SUCCESS && nonempty) {
        lock.lock();
        impl.counter.submitted(now_ns(), synthetic, new_content);
    }
    return result;
}

} // namespace xrfg
