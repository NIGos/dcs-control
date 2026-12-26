#include "dcs_vram_probe.hpp"
#include "dcs_transport_worker.hpp"
#include "dcs_quad_focus_env.hpp"
#include "depth_formats.hpp"
#include "dcs_nr_failure_latch.hpp"
#include "d3d11_write_bindings.hpp"
#include "dlss_nr_input.hpp"
#include "d3d11_d3d12_transport.hpp"
#include "d3d12_ngx_dispatch.hpp"

#include "diagnostics.hpp"
#include "peripheral_dlaa.hpp"
#include "gaze_foveation.hpp"
#include "runtime.hpp"

#include <d3d11_4.h>
#include "d3d_shaders.hpp"
#include "crop_motion.hpp"
#include "transport_geometry.hpp"
#include <dxgi1_4.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace cheeky::foveated_dlss {
namespace {

constexpr std::uint32_t transport_slot_count = 3U;
constexpr std::uint32_t dlss_feature_flag_mv_low_res = 1U << 1U;
constexpr std::uint32_t dlss_feature_flag_depth_inverted = 1U << 3U;
std::atomic<std::uint64_t> shared_texture_failure_sequence{};
std::atomic<std::uint64_t> ngx_callback_failure_sequence{};

[[nodiscard]] bool should_trace_shared_texture_failure() noexcept {
    const auto sequence = shared_texture_failure_sequence.fetch_add(
        1U, std::memory_order_relaxed
    );
    return sequence < 16U || sequence % 300U == 0U;
}

template <typename T>
void release(T*& value) noexcept {
    if (value != nullptr) {
        value->Release();
        value = nullptr;
    }
}

[[nodiscard]] ID3D11Resource* get_resource(
    const NgxParameters* const parameters,
    const char* const name
) noexcept {
    ID3D11Resource* resource{};
    return parameters != nullptr && ngx_succeeded(parameters->Get(name, &resource))
        ? resource
        : nullptr;
}

[[nodiscard]] float get_float(
    const NgxParameters* const parameters,
    const char* const name,
    const float fallback = 0.0F
) noexcept {
    float value{};
    return parameters != nullptr && ngx_succeeded(parameters->Get(name, &value))
        ? value
        : fallback;
}

[[nodiscard]] int get_int(
    const NgxParameters* const parameters,
    const char* const name
) noexcept {
    int value{};
    return parameters != nullptr && ngx_succeeded(parameters->Get(name, &value))
        ? value
        : 0;
}

[[nodiscard]] std::uint32_t get_integer_bits(
    const NgxParameters* const parameters,
    const char* const name
) noexcept {
    int value{};
    if (parameters != nullptr && ngx_succeeded(parameters->Get(name, &value))) {
        return static_cast<std::uint32_t>(value);
    }
    return get_ui(parameters, name);
}

[[nodiscard]] bool in_bounds(
    const std::uint32_t base,
    const std::uint32_t size,
    const std::uint32_t capacity
) noexcept {
    return base <= capacity && size <= capacity - base;
}

struct InitContract {
    unsigned long long application_id{};
    std::wstring application_data_path;
    const void* feature_common_info{};
    std::uint32_t sdk_version{};
    bool valid{};
};

std::mutex transport_mutex;
InitContract init_contract;

// Keep this storage independent of the captured game initialization contract:
// a later game Init must not invalidate pointers retained by private NGX.
struct TransportFeaturePaths {
    std::array<std::wstring, 2> directories;
    std::array<const wchar_t*, 2> pointers{};
    NgxFeatureCommonInfo info{};
    bool ready{};
};
TransportFeaturePaths transport_feature_paths;

const void* private_feature_common_info() {
    if (init_contract.feature_common_info) return init_contract.feature_common_info;
    auto& paths = transport_feature_paths;
    if (!paths.ready) {
        // The processing DLL may live below the game directory. Explicitly
        // register the already loaded SR library's directory, then the EXE
        // directory, rather than relying on NGX's calling-module search path.
        const HMODULE modules[]{GetModuleHandleW(L"nvngx_dlss.dll"), nullptr};
        for (unsigned i = 0; i < 2; ++i) {
            if (i == 0 && !modules[i]) continue;
            std::array<wchar_t, 32768> buffer{};
            const auto length = GetModuleFileNameW(modules[i], buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length || length >= buffer.size()) continue;
            std::wstring directory(buffer.data(), length);
            const auto slash = directory.find_last_of(L"\\/");
            if (slash == std::wstring::npos) continue;
            directory.resize(slash);
            auto& count = paths.info.path_list.count;
            if (count && directory == paths.directories[0]) continue;
            paths.directories[count] = std::move(directory);
            paths.pointers[count] = paths.directories[count].c_str();
            trace_event("Private D3D12 NGX feature search path=%ls", paths.pointers[count]);
            ++count;
        }
        paths.info.path_list.paths = paths.pointers.data();
        paths.ready = true;
    }
    return paths.info.path_list.count ? &paths.info : nullptr;
}

struct SharedTexture {
    ID3D12Resource* resource12{};
    ID3D11Texture2D* texture11{};
    ID3D11UnorderedAccessView* uav11{}; // Cached R32_FLOAT UAV for depth conversion.
    std::uint32_t width{}, height{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    D3D12_RESOURCE_FLAGS flags{};
};

// DCS VR Control: one shared texture set per view. D3D11 and the private D3D12
// queue are serialized by the shared fence on every frame: D3D11 writes the
// inputs, signals, D3D12 waits; D3D12 signals and D3D11 waits before any later
// D3D11 command (composite, NR copies, the next frame's input copies). A second
// or third texture copy therefore never overlapped. Only CPU-reset objects
// (command allocators, timing queries) need one copy per in-flight ring slot.
// Error paths that could not queue the D3D11 wait mark the view unordered and
// the next frame waits on the CPU (TransportView::unordered).
struct TransportTextures {
    SharedTexture color;
    SharedTexture depth;
    SharedTexture motion_vectors;
    SharedTexture output;
    SharedTexture peripheral_color;
    SharedTexture peripheral_depth;
    SharedTexture peripheral_motion_vectors;
    SharedTexture peripheral_output;
    bool nr_before{};
    SharedTexture nr_color;
    SharedTexture nr_depth;
    SharedTexture nr_motion_vectors;
    SharedTexture dcs_exposure; // DCS Control: the game's ExposureTexture (auto exposure off, or for DLSS 5).
    bool native_sr{}; // NR-only on the game's own DX11 DLSS: no SR textures.
    bool nr_in_place{}; // NR before upscaling runs on the SR input textures.
    std::uint32_t input_width{};
    std::uint32_t input_height{};
    std::uint32_t sr_motion_width{}, sr_motion_height{};
    std::uint32_t output_width{};
    std::uint32_t output_height{};
    std::uint32_t peripheral_render_width{};
    std::uint32_t peripheral_render_height{};
    std::uint32_t peripheral_output_width{};
    std::uint32_t peripheral_output_height{};
    std::uint32_t peripheral_motion_width{};
    std::uint32_t peripheral_motion_height{};
    bool peripheral_enabled{};
    std::uint32_t nr_input_width{};
    std::uint32_t nr_input_height{};
    std::uint32_t nr_output_width{};
    std::uint32_t nr_output_height{};
    std::uint32_t nr_motion_width{};
    std::uint32_t nr_motion_height{};
    DXGI_FORMAT color_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT motion_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT output_format{DXGI_FORMAT_UNKNOWN};
};

struct TransportSlot {
    bool nr_before{}; // Processing order of this slot's pending timing queries.
    ID3D12CommandAllocator* allocator{};
    ID3D12CommandAllocator* nr_allocator{};
    ID3D11Query* timing_disjoint{};
    ID3D11Query* timing_begin{};
    ID3D11Query* timing_end{};
    bool timing_pending{};
    ID3D12QueryHeap* dlss_timing_heap{};
    ID3D12Resource* dlss_timing_readback{};
    bool dlss_timing_initialized{};
    bool dlss_timing_pending{};
    std::uint32_t dlss_timing_query_count{};
    bool dlss_peripheral_timing_recorded{};
    bool dlss_nr_timing_foveated{};
    std::uint64_t done_value{};
};

struct TransportView {
    DlssViewId view_id{};
    std::array<TransportSlot, transport_slot_count> slots{};
    std::uint32_t next_slot{};
    TransportTextures textures{};
    bool unordered{};
    // DCS Control: the last exposure state logged for this view (dcs_transport_exposure.inc).
    std::uint64_t dcs_exposure_logged{~0ULL};
    float dcs_exposure_logged_pre{-1.0F}, dcs_exposure_logged_scale{-1.0F};
};

struct TransportDevice {
    HMODULE feature_module{};
    struct SharingPreference {
        DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
        D3D12_RESOURCE_FLAGS flags{};
        bool from_d3d11{};
    };
    std::array<SharingPreference, 16> sharing_preferences{};
    ID3D11Device* device11{};
    ID3D11Device1* device11_1{};
    ID3D11Device5* device11_5{};
    ID3D12Device* device12{};
    ID3D12CommandQueue* queue12{};
    ID3D12GraphicsCommandList* command_list12{};
    ID3D11Fence* fence11{};
    ID3D12Fence* fence12{};
    HANDLE slot_ready_event{};
    std::uint64_t slot_waits{};
    struct DepthSourceView { ID3D11Resource* source{}; DXGI_FORMAT format{}; ID3D11ShaderResourceView* srv{}; };
    std::array<DepthSourceView, 4> depth_source_views{};
    std::uint32_t next_depth_source_view{};
    ID3D11ComputeShader* depth_shader{};
    ID3D11Buffer* depth_constants{};
    NgxParameters* ngx_parameters{};
    std::deque<TransportView> views;
    std::uint64_t next_fence_value{1U};
    std::uint64_t timestamp_frequency{};
    NgxD3D12Shutdown1Fn shutdown{};
    bool ngx_initialized{};
    bool format_support_logged{};
    bool dcs_exposure_named{}; // DCS Control: DLSS.Pre.Exposure / DLSS.Exposure.Scale written to ngx_parameters.
    ULONGLONG initialization_retry_after{};
};

std::deque<TransportDevice> transport_devices;

constexpr char depth_shader_source[] = R"(
Texture2D<float> SourceDepth : register(t0);
RWTexture2D<float> PackedDepth : register(u0);
cbuffer Constants : register(b0) { uint2 SourceBase; uint2 PackedSize; };
[numthreads(16, 16, 1)]
void Main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= PackedSize)) return;
    PackedDepth[id.xy] = SourceDepth.Load(int3(SourceBase + id.xy, 0));
}
)";

void release_shared_texture(SharedTexture& texture) noexcept {
    release(texture.uav11);
    release(texture.texture11);
    release(texture.resource12);
    texture = {};
}

void release_slot(TransportSlot& slot) noexcept {
    release(slot.dlss_timing_readback);
    release(slot.dlss_timing_heap);
    release(slot.timing_end);
    release(slot.timing_begin);
    release(slot.timing_disjoint);
    release(slot.nr_allocator);
    release(slot.allocator);
    slot = {};
}

void release_textures(TransportTextures& textures) noexcept {
    release_shared_texture(textures.output);
    release_shared_texture(textures.motion_vectors);
    release_shared_texture(textures.depth);
    release_shared_texture(textures.color);
    release_shared_texture(textures.peripheral_output);
    release_shared_texture(textures.peripheral_motion_vectors);
    release_shared_texture(textures.peripheral_depth);
    release_shared_texture(textures.peripheral_color);
    release_shared_texture(textures.nr_motion_vectors);
    release_shared_texture(textures.nr_depth);
    release_shared_texture(textures.nr_color);
    release_shared_texture(textures.dcs_exposure);
    textures = {};
}

// Slots' allocators and textures, and the view's private DX12 features, may
// still be referenced by queued private work. D3D12 forbids releasing them
// before that work completes; NVIDIA's driver bugchecked (0x139, corrupted list
// entry) when BG3 re-created its DLSS features on closing the save screen.
[[nodiscard]] std::uint64_t pending_work(const TransportView& view) noexcept {
    std::uint64_t pending{};
    for (const auto& slot : view.slots) pending = (std::max)(pending, slot.done_value);
    return pending;
}

// DCS VR Control: wait_ms bounds the wait; false when it ran out with the work still pending.
bool drain_transport_work(TransportDevice& device, const std::uint64_t pending,
    const std::uint32_t wait_ms = dcs_transport_release_wait_forever) noexcept {
    if (!pending) return true; // No private submissions (including partial initialization).
    // Teardown also releases global SR/NR resources immediately after this
    // returns. A timeout cannot safely defer just the transport slots.
    // Keep every owner alive until completion or confirmed device removal.
    const auto removed = [&] {
        return device.device12 && FAILED(device.device12->GetDeviceRemovedReason());
    };
    if (removed()) return true;
    if (device.device11 != nullptr) {
        ID3D11DeviceContext* context{};
        device.device11->GetImmediateContext(&context);
        if (context != nullptr) {
            // Private work can wait on a DX11 signal still buffered here.
            context->Flush();
            context->Release();
        }
    }
    // Fence the queue again: the final NR submission may have executed even
    // when its Signal failed, leaving the slot's previous done_value stale.
    const auto target = device.next_fence_value++;
    bool signaled{};
    bool warned{};
    const auto start = GetTickCount64();
    for (;;) {
        if (removed()) return true;
        if (!signaled && device.queue12 && device.fence12)
            signaled = SUCCEEDED(device.queue12->Signal(device.fence12, target));
        const auto completed = device.fence12 ? device.fence12->GetCompletedValue() : 0;
        if (signaled && completed >= target) return true;
        if (wait_ms != dcs_transport_release_wait_forever && GetTickCount64() - start >= wait_ms) {
            trace_event("Transport release gave up waiting for private DX12 work after %u ms fence=%llu completed=%llu "
                "signaled=%u; resources kept, released on a later call", wait_ms, static_cast<unsigned long long>(target),
                static_cast<unsigned long long>(completed), signaled ? 1U : 0U);
            return false;
        }
        if (!warned && GetTickCount64() - start >= 2000U) {
            trace_event("Transport release still waiting for private DX12 work fence=%llu completed=%llu signaled=%u; retaining resources",
                static_cast<unsigned long long>(target), static_cast<unsigned long long>(completed),
                signaled ? 1U : 0U);
            warned = true;
        }
        // Polling needs no event allocation/registration, and never leaves a
        // pending completion notification referring to a closed event handle.
        Sleep(1);
    }
}

void release_device(TransportDevice& device) noexcept {
    std::uint64_t pending{};
    for (const auto& view : device.views) pending = (std::max)(pending, pending_work(view));
    drain_transport_work(device, pending);
    for (auto& view : device.views) {
        release_peripheral_dlaa_view(view.view_id);
        release_d3d12_view(view.view_id);
    }
    if (device.ngx_parameters != nullptr) {
        device.ngx_parameters->Set(
            "Color", static_cast<ID3D12Resource*>(nullptr)
        );
        device.ngx_parameters->Set(
            "Depth", static_cast<ID3D12Resource*>(nullptr)
        );
        device.ngx_parameters->Set(
            "MotionVectors", static_cast<ID3D12Resource*>(nullptr)
        );
        device.ngx_parameters->Set(
            "ExposureTexture", static_cast<ID3D12Resource*>(nullptr)
        );
        device.ngx_parameters->Set(
            "Output", static_cast<ID3D12Resource*>(nullptr)
        );
    }
    for (auto& view : device.views) {
        for (auto& slot : view.slots) release_slot(slot);
        release_textures(view.textures);
    }
    device.views.clear();
    // DCS Control (F): parked private features of this device go before its NGX shutdown.
    if (device.device12 != nullptr) { dcs_release_parked_d3d12(device.device12); dcs_release_parked_nr(); }
    if (device.ngx_initialized && device.shutdown != nullptr &&
        device.device12 != nullptr) {
        // DCS Control (audit 2026-12-08): a status of its own second, null r8 and r9 (NgxD3D12Shutdown1Fn). Round 7
        // review (M4): the low 32 bits of a 16-byte aligned, zeroed buffer, so a wider write cannot clobber the stack.
        alignas(16) std::uint64_t status[2]{0xFFFFFFFFU, 0U};
        static_cast<void>(device.shutdown(device.device12, reinterpret_cast<std::uint32_t*>(status), nullptr, nullptr));
    }
    for (auto& cached : device.depth_source_views) { release(cached.srv); cached = {}; }
    release(device.depth_constants);
    release(device.depth_shader);
    if (device.slot_ready_event) CloseHandle(device.slot_ready_event);
    device.slot_ready_event = nullptr;
    release(device.fence12);
    release(device.fence11);
    release(device.command_list12);
    release(device.queue12);
    release(device.device12);
    release(device.device11_5);
    release(device.device11_1);
    release(device.device11);
    device.ngx_parameters = nullptr;
}

[[nodiscard]] int capture_transport_exception(
    const EXCEPTION_POINTERS* const exception,
    DWORD& exception_code
) noexcept {
    exception_code = exception != nullptr &&
        exception->ExceptionRecord != nullptr
        ? exception->ExceptionRecord->ExceptionCode
        : EXCEPTION_NONCONTINUABLE_EXCEPTION;
    return EXCEPTION_EXECUTE_HANDLER;
}

[[nodiscard]] NgxResult call_init_ext_guarded(
    const NgxD3D12InitExtFn init,
    const unsigned long long application_id,
    const wchar_t* const application_data_path,
    ID3D12Device* const device,
    const int sdk_version,
    const void* const feature_common_info,
    DWORD& exception_code
) noexcept {
    exception_code = 0U;
    __try {
        return init(
            application_id,
            application_data_path,
            device,
            sdk_version,
            feature_common_info
        );
    } __except (capture_transport_exception(
            GetExceptionInformation(), exception_code)) {
        return 0xBAD0FFFFU;
    }
}

[[nodiscard]] NgxResult allocate_parameters_guarded(
    const NgxD3D12AllocateParametersFn allocate,
    NgxParameters** const parameters,
    DWORD& exception_code
) noexcept {
    exception_code = 0U;
    __try {
        return allocate(parameters);
    } __except (capture_transport_exception(
            GetExceptionInformation(), exception_code)) {
        return 0xBAD0FFFFU;
    }
}

[[nodiscard]] bool try_create_shared_texture12(
    TransportDevice& device,
    const char* const label,
    const std::uint32_t width,
    const std::uint32_t height,
    const DXGI_FORMAT format,
    const D3D12_RESOURCE_FLAGS flags,
    SharedTexture& texture
) noexcept {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask = 1U;
    heap.VisibleNodeMask = 1U;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1U;
    desc.MipLevels = 1U;
    desc.Format = format;
    desc.SampleDesc.Count = 1U;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = flags | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    auto result = device.device12->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_SHARED, &desc,
        D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&texture.resource12)
    );
    HANDLE handle{};
    if (SUCCEEDED(result)) {
        result = device.device12->CreateSharedHandle(
            texture.resource12, nullptr, GENERIC_ALL, nullptr, &handle
        );
    }
    if (SUCCEEDED(result)) {
        result = device.device11_1->OpenSharedResource1(
            handle, IID_PPV_ARGS(&texture.texture11)
        );
    }
    if (handle != nullptr) CloseHandle(handle);
    if (SUCCEEDED(result)) {
        trace_event(
            "Transport texture %s shared via D3D12->D3D11 "
            "size=%ux%u format=%u flags12=0x%X",
            label, width, height, static_cast<unsigned int>(format),
            static_cast<unsigned int>(desc.Flags)
        );
        return true;
    }

    if (should_trace_shared_texture_failure()) trace_event(
        "Transport texture %s D3D12->D3D11 failed hr=0x%08X; "
        "sharing route unavailable",
        label, static_cast<unsigned int>(result)
    );
    release_shared_texture(texture);
    return false;
}

[[nodiscard]] bool try_create_shared_texture11(
    TransportDevice& device, const char* label,
    std::uint32_t width, std::uint32_t height, DXGI_FORMAT format,
    D3D12_RESOURCE_FLAGS flags, SharedTexture& texture
) noexcept {
    D3D11_TEXTURE2D_DESC desc11{};
    desc11.Width = width;
    desc11.Height = height;
    desc11.MipLevels = 1U;
    desc11.ArraySize = 1U;
    desc11.Format = format;
    desc11.SampleDesc.Count = 1U;
    desc11.Usage = D3D11_USAGE_DEFAULT;
    desc11.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if ((flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0U) {
        desc11.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    }
    desc11.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
        D3D11_RESOURCE_MISC_SHARED;
    auto result = device.device11->CreateTexture2D(
        &desc11, nullptr, &texture.texture11
    );
    IDXGIResource1* shared_resource{};
    if (SUCCEEDED(result)) {
        result = texture.texture11->QueryInterface(
            IID_PPV_ARGS(&shared_resource)
        );
    }
    HANDLE handle{};
    if (SUCCEEDED(result)) {
        result = shared_resource->CreateSharedHandle(
            nullptr,
            DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
            nullptr,
            &handle
        );
    }
    release(shared_resource);
    if (SUCCEEDED(result)) {
        result = device.device12->OpenSharedHandle(
            handle, IID_PPV_ARGS(&texture.resource12)
        );
    }
    if (handle != nullptr) CloseHandle(handle);
    if (FAILED(result)) {
        if (should_trace_shared_texture_failure()) trace_event(
            "Transport texture %s D3D11->D3D12 failed "
            "hr=0x%08X size=%ux%u format=%u bind11=0x%X misc11=0x%X",
            label, static_cast<unsigned int>(result), width, height,
            static_cast<unsigned int>(format),
            static_cast<unsigned int>(desc11.BindFlags),
            static_cast<unsigned int>(desc11.MiscFlags)
        );
        release_shared_texture(texture);
        return false;
    }
    trace_event(
        "Transport texture %s shared via D3D11->D3D12 "
        "size=%ux%u format=%u bind11=0x%X misc11=0x%X",
        label, width, height, static_cast<unsigned int>(format),
        static_cast<unsigned int>(desc11.BindFlags),
        static_cast<unsigned int>(desc11.MiscFlags)
    );
    return true;
}

[[nodiscard]] bool create_shared_texture(
    TransportDevice& device, const char* label,
    std::uint32_t width, std::uint32_t height, DXGI_FORMAT format,
    D3D12_RESOURCE_FLAGS flags, SharedTexture& texture
) noexcept {
    if (texture.resource12 && texture.texture11 && texture.width == width &&
        texture.height == height && texture.format == format && texture.flags == flags) return true;
    // DCS VR Control: another view's texture in the same role (the same member
    // of TransportTextures), size, format and flags, shared with one more
    // reference instead of a new allocation.
    const TransportTextures* own{};
    for (const auto& view : device.views) {
        const auto* begin = reinterpret_cast<const char*>(&view.textures);
        const auto* at = reinterpret_cast<const char*>(&texture);
        if (at >= begin && at < begin + sizeof(TransportTextures)) { own = &view.textures; break; }
    }
    if (own) {
        const auto offset = reinterpret_cast<const char*>(&texture) - reinterpret_cast<const char*>(own);
        for (const auto& view : device.views) {
            if (&view.textures == own) continue;
            const auto& other = *reinterpret_cast<const SharedTexture*>(
                reinterpret_cast<const char*>(&view.textures) + offset);
            if (!other.resource12 || !other.texture11 || other.width != width || other.height != height ||
                other.format != format || other.flags != flags) continue;
            release_shared_texture(texture);
            texture = other;
            texture.resource12->AddRef();
            texture.texture11->AddRef();
            if (texture.uav11) texture.uav11->AddRef();
            trace_event("Transport texture %s %ux%u shared with view=%llu", label, width, height,
                static_cast<unsigned long long>(view.view_id));
            return true;
        }
    }

    // Only called after the view's last private submission completed. Release the
    // resized texture before allocating to avoid doubling its VRAM footprint.
    release_shared_texture(texture);
    TransportDevice::SharingPreference* preference{};
    for (auto& entry : device.sharing_preferences) {
        if (entry.format == format && entry.flags == flags) { preference = &entry; break; }
        if (!preference && entry.format == DXGI_FORMAT_UNKNOWN) preference = &entry;
    }
    const bool prefer11 = preference && preference->format == format && preference->from_d3d11;
    const auto attempt = [&](bool from11) {
        const bool succeeded = from11
            ? try_create_shared_texture11(device, label, width, height, format, flags, texture)
            : try_create_shared_texture12(device, label, width, height, format, flags, texture);
        if (succeeded) {
            texture.width = width; texture.height = height;
            texture.format = format; texture.flags = flags;
            if (preference) *preference = {format, flags, from11};
        }
        return succeeded;
    };
    // Preference is an optimization, never a permanent blacklist. A different
    // size or driver condition can make the other direction necessary again.
    return attempt(prefer11) || attempt(!prefer11);
}

[[nodiscard]] bool create_depth_converter(TransportDevice& device) noexcept {
    const auto shader_result = device.device11->CreateComputeShader(
        d3d_shaders::transport_depth11.data, d3d_shaders::transport_depth11.size, nullptr,
        &device.depth_shader
    );
    if (FAILED(shader_result)) return false;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = 16U;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device.device11->CreateBuffer(
        &desc, nullptr, &device.depth_constants
    ));
}

void trace_format_support(
    ID3D11Device* const device,
    const char* const label,
    const DXGI_FORMAT format
) noexcept {
    UINT support{};
    const auto result = device->CheckFormatSupport(format, &support);
    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support2{format, 0U};
    const auto result2 = device->CheckFeatureSupport(
        D3D11_FEATURE_FORMAT_SUPPORT2,
        &support2,
        sizeof(support2)
    );
    trace_event(
        "D3D11 transport format %s=%u support hr=0x%08X raw=0x%08X "
        "support2Hr=0x%08X raw2=0x%08X texture2d=%u srv=%u rtv=%u "
        "uavLoad=%u uavStore=%u",
        label,
        static_cast<unsigned int>(format),
        static_cast<unsigned int>(result),
        support,
        static_cast<unsigned int>(result2),
        static_cast<unsigned int>(support2.OutFormatSupport2),
        (support & D3D11_FORMAT_SUPPORT_TEXTURE2D) != 0U,
        (support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) != 0U,
        (support & D3D11_FORMAT_SUPPORT_RENDER_TARGET) != 0U,
        (support2.OutFormatSupport2 &
            D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0U,
        (support2.OutFormatSupport2 &
            D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0U
    );
}

[[nodiscard]] bool create_transport_device(
    ID3D11Device* const device11,
    const D3D11TransportNgx& ngx,
    TransportDevice& device
) noexcept {
    if (!init_contract.valid || ngx.runtime_module == nullptr ||
        ngx.init_ext == nullptr || ngx.allocate_parameters == nullptr ||
        ngx.shutdown == nullptr ||
        device11 == nullptr) {
        return false;
    }
    std::array<wchar_t, MAX_PATH> runtime_path{};
    static_cast<void>(GetModuleFileNameW(
        ngx.runtime_module,
        runtime_path.data(),
        static_cast<DWORD>(runtime_path.size())
    ));
    trace_event(
        "Private D3D12 NGX runtime=%ls initExt=%p allocate=%p "
        "create=%p evaluate=%p release=%p shutdown=%p",
        runtime_path.data(),
        reinterpret_cast<void*>(ngx.init_ext),
        reinterpret_cast<void*>(ngx.allocate_parameters),
        reinterpret_cast<void*>(ngx.backend.create_feature),
        reinterpret_cast<void*>(ngx.backend.evaluate_feature),
        reinterpret_cast<void*>(ngx.backend.release_feature),
        reinterpret_cast<void*>(ngx.shutdown)
    );
    device.device11 = device11;
    device.device11->AddRef();
    D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
    const auto options_result = device11->CheckFeatureSupport(
        D3D11_FEATURE_D3D11_OPTIONS,
        &options,
        sizeof(options)
    );
    trace_event(
        "D3D11 transport sharing capabilities hr=0x%08X "
        "ExtendedResourceSharing=%u",
        static_cast<unsigned int>(options_result),
        SUCCEEDED(options_result) ? options.ExtendedResourceSharing : 0U
    );
    if (FAILED(device11->QueryInterface(IID_PPV_ARGS(&device.device11_1))) ||
        FAILED(device11->QueryInterface(IID_PPV_ARGS(&device.device11_5)))) {
        release_device(device);
        return false;
    }

    IDXGIDevice* dxgi_device{};
    IDXGIAdapter* adapter{};
    if (FAILED(device11->QueryInterface(IID_PPV_ARGS(&dxgi_device))) ||
        FAILED(dxgi_device->GetAdapter(&adapter)) ||
        FAILED(D3D12CreateDevice(
            adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device.device12)))) {
        release(adapter);
        release(dxgi_device);
        release_device(device);
        return false;
    }
    release(adapter);
    release(dxgi_device);

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(device.device12->CreateCommandQueue(
            &queue_desc, IID_PPV_ARGS(&device.queue12)))) {
        release_device(device);
        return false;
    }
    if (FAILED(device.queue12->GetTimestampFrequency(
            &device.timestamp_frequency))) {
        device.timestamp_frequency = 0U;
        trace_event("D3D12 transport timestamp frequency unavailable");
    }
    ID3D12CommandAllocator* initial_allocator{};
    if (FAILED(device.device12->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&initial_allocator))) ||
        FAILED(device.device12->CreateCommandList(
            0U, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_allocator, nullptr,
            IID_PPV_ARGS(&device.command_list12)))) {
        release(initial_allocator);
        release_device(device);
        return false;
    }
    static_cast<void>(device.command_list12->Close());
    release(initial_allocator);

    if (FAILED(device.device11_5->CreateFence(
            0U, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&device.fence11)))) {
        release_device(device);
        return false;
    }
    HANDLE fence_handle{};
    if (FAILED(device.fence11->CreateSharedHandle(
            nullptr, GENERIC_ALL, nullptr, &fence_handle)) ||
        FAILED(device.device12->OpenSharedHandle(
            fence_handle, IID_PPV_ARGS(&device.fence12)))) {
        if (fence_handle != nullptr) CloseHandle(fence_handle);
        release_device(device);
        return false;
    }
    CloseHandle(fence_handle);

    if (!create_depth_converter(device)) {
        release_device(device);
        return false;
    }

    DWORD init_exception{};
    const auto init_result = call_init_ext_guarded(
        ngx.init_ext,
        init_contract.application_id,
        init_contract.application_data_path.c_str(),
        device.device12,
        static_cast<int>(init_contract.sdk_version),
        private_feature_common_info(),
        init_exception
    );
    trace_event(
        "Private D3D12 NGX Init_Ext app=%llu sdk=%u result=0x%08X "
        "exception=0x%08X",
        init_contract.application_id,
        init_contract.sdk_version,
        static_cast<unsigned int>(init_result),
        static_cast<unsigned int>(init_exception)
    );
    if (init_exception != 0U || !ngx_succeeded(init_result)) {
        release_device(device);
        return false;
    }
    device.ngx_initialized = true;
    device.shutdown = ngx.shutdown;
    DWORD allocate_exception{};
    const auto allocate_result = allocate_parameters_guarded(
        ngx.allocate_parameters,
        &device.ngx_parameters,
        allocate_exception
    );
    trace_event(
        "Private D3D12 NGX AllocateParameters result=0x%08X "
        "exception=0x%08X parameters=%p",
        static_cast<unsigned int>(allocate_result),
        static_cast<unsigned int>(allocate_exception),
        device.ngx_parameters
    );
    if (allocate_exception != 0U || !ngx_succeeded(allocate_result) ||
        device.ngx_parameters == nullptr) {
        release_device(device);
        return false;
    }
    return true;
}

// DCS Control (Q_LOAD3D_BURST #1): where the private device is being made (logged with its time); null = upstream's
// first focus evaluation.
thread_local const char* dcs_device_create_site{};

[[nodiscard]] TransportDevice* find_or_create_device(
    ID3D11Device* const device11,
    const D3D11TransportNgx& ngx
) noexcept {
    TransportDevice* entry{};
    for (auto& device : transport_devices) {
        if (device.device11 != device11 || device.feature_module != ngx.feature_module) continue;
        if (device.ngx_initialized) return &device;
        if (GetTickCount64() < device.initialization_retry_after) return nullptr;
        entry = &device;
        break;
    }
    if (!entry) {
        transport_devices.emplace_back();
        entry = &transport_devices.back();
        // Retain identity across failures so a recycled COM address cannot
        // inherit another device's retry deadline.
        entry->feature_module = ngx.feature_module;
        entry->device11 = device11;
        device11->AddRef();
    }
    TransportDevice created{};
    LARGE_INTEGER dcs_create_started{}, dcs_create_ended{}, dcs_create_frequency{};
    QueryPerformanceCounter(&dcs_create_started);
    const double dcs_vram_before = dcs_process_vram_mb();
    const bool dcs_device_created = create_transport_device(device11, ngx, created);
    const double dcs_vram_after = dcs_process_vram_mb();
    QueryPerformanceCounter(&dcs_create_ended);
    QueryPerformanceFrequency(&dcs_create_frequency);
    trace_event("Private D3D12 device + NGX init %s in %.1f ms at %s", dcs_device_created ? "made" : "failed",
        dcs_create_frequency.QuadPart ? 1000.0 * static_cast<double>(dcs_create_ended.QuadPart - dcs_create_started.QuadPart) /
            static_cast<double>(dcs_create_frequency.QuadPart) : 0.0,
        dcs_device_create_site ? dcs_device_create_site : "the first focus evaluation (render thread, inside the frame)");
    if (dcs_device_created) // Failed attempts retry every 5 s; only the one that succeeds is measured.
        trace_event("VRAM_STAGE private D3D12 device + NGX init vram_before_mb=%.1f vram_after_mb=%.1f delta_mb=%+.1f",
            dcs_vram_before, dcs_vram_after, dcs_vram_after - dcs_vram_before);
    if (!dcs_device_created) {
        // Device/NGX initialization can take tens of milliseconds. Retrying
        // every frame makes even the native DX11 fallback unusably slow.
        entry->initialization_retry_after = GetTickCount64() + 5000ULL;
        trace_event("Private DX12 transport initialization failed; retry deferred for 5 seconds");
        return nullptr;
    }
    release(entry->device11);
    created.feature_module = ngx.feature_module;
    *entry = std::move(created);
    return entry;
}

[[nodiscard]] TransportView* find_or_create_view(
    TransportDevice& device,
    const DlssViewId view_id
) {
    for (auto& view : device.views) {
        if (view.view_id == view_id) return &view;
    }
    device.views.push_back(TransportView{});
    device.views.back().view_id = view_id;
    return &device.views.back();
}

[[nodiscard]] bool slot_matches(
    const TransportTextures& slot,
    const CropGeometry& crop,
    const std::uint32_t sr_motion_width,
    const std::uint32_t sr_motion_height,
    const std::uint32_t render_width,
    const std::uint32_t render_height,
    const std::uint32_t output_width,
    const std::uint32_t output_height,
    const std::uint32_t motion_width,
    const std::uint32_t motion_height,
    const bool nr_enabled,
    const std::uint32_t peripheral_render_width,
    const std::uint32_t peripheral_render_height,
    const std::uint32_t peripheral_output_width,
    const std::uint32_t peripheral_output_height,
    const std::uint32_t peripheral_motion_width,
    const std::uint32_t peripheral_motion_height,
    const bool peripheral_enabled,
    const DXGI_FORMAT color_format,
    const DXGI_FORMAT motion_format,
    const DXGI_FORMAT output_format,
    const bool nr_before,
    const bool nr_in_place
) noexcept {
    return slot.nr_before == nr_before && (slot.native_sr || slot.color.resource12 != nullptr) &&
        slot.input_width == crop.input_width &&
        slot.input_height == crop.input_height &&
        slot.output_width == crop.output_width &&
        slot.output_height == crop.output_height &&
        slot.sr_motion_width == sr_motion_width && slot.sr_motion_height == sr_motion_height &&
        slot.color_format == color_format &&
        slot.motion_format == motion_format &&
        slot.output_format == output_format &&
        (!peripheral_enabled || (
            slot.peripheral_enabled &&
            slot.peripheral_color.resource12 != nullptr &&
            slot.peripheral_depth.resource12 != nullptr &&
            slot.peripheral_motion_vectors.resource12 != nullptr &&
            slot.peripheral_output.resource12 != nullptr &&
            slot.peripheral_render_width == peripheral_render_width &&
            slot.peripheral_render_height == peripheral_render_height &&
            slot.peripheral_output_width == peripheral_output_width &&
            slot.peripheral_output_height == peripheral_output_height &&
            slot.peripheral_motion_width == peripheral_motion_width &&
            slot.peripheral_motion_height == peripheral_motion_height
        )) &&
        slot.nr_in_place == nr_in_place &&
        (!nr_enabled || nr_in_place || (
            slot.nr_color.resource12 != nullptr &&
            slot.nr_input_width == render_width &&
            slot.nr_input_height == render_height &&
            slot.nr_output_width == output_width &&
            slot.nr_output_height == output_height &&
            slot.nr_motion_width == motion_width &&
            slot.nr_motion_height == motion_height
        ));
}

[[nodiscard]] bool initialize_slot(
    TransportDevice& device,
    TransportSlot& slot,
    TransportTextures& textures,
    const CropGeometry& crop,
    const std::uint32_t sr_motion_width,
    const std::uint32_t sr_motion_height,
    const std::uint32_t render_width,
    const std::uint32_t render_height,
    const std::uint32_t output_width,
    const std::uint32_t output_height,
    const std::uint32_t motion_width,
    const std::uint32_t motion_height,
    const bool nr_enabled,
    const std::uint32_t peripheral_render_width,
    const std::uint32_t peripheral_render_height,
    const std::uint32_t peripheral_output_width,
    const std::uint32_t peripheral_output_height,
    const std::uint32_t peripheral_motion_width,
    const std::uint32_t peripheral_motion_height,
    const bool peripheral_enabled,
    const DXGI_FORMAT color_format,
    const DXGI_FORMAT motion_format,
    const DXGI_FORMAT output_format,
    const bool nr_before,
    const bool textures_ready,
    const bool nr_in_place
) noexcept {
    // Slot is idle; preserve textures with matching descriptors and all
    // size-independent allocator/query objects instead of tearing it all down.
    if (!device.format_support_logged) {
        trace_format_support(device.device11, "color", color_format);
        trace_format_support(device.device11, "depth", DXGI_FORMAT_R32_FLOAT);
        trace_format_support(
            device.device11, "motion vectors", motion_format
        );
        trace_format_support(device.device11, "output", output_format);
        device.format_support_logged = true;
    }
    D3D11_QUERY_DESC disjoint_desc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0U};
    D3D11_QUERY_DESC timestamp_desc{D3D11_QUERY_TIMESTAMP, 0U};
    const auto allocator_result = slot.allocator ? S_OK : device.device12->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator)
    );
    const auto nr_allocator_result = FAILED(allocator_result) || !nr_enabled || slot.nr_allocator
        ? allocator_result
        : device.device12->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&slot.nr_allocator)
        );
    const auto disjoint_result = FAILED(nr_allocator_result)
        ? nr_allocator_result
        : slot.timing_disjoint ? S_OK : device.device11->CreateQuery(&disjoint_desc, &slot.timing_disjoint);
    const auto begin_result = FAILED(disjoint_result)
        ? disjoint_result
        : slot.timing_begin ? S_OK : device.device11->CreateQuery(&timestamp_desc, &slot.timing_begin);
    const auto end_result = FAILED(begin_result)
        ? begin_result
        : slot.timing_end ? S_OK : device.device11->CreateQuery(&timestamp_desc, &slot.timing_end);
    if (FAILED(end_result)) {
        trace_event(
            "Transport command allocator/query creation failed hr=0x%08X",
            static_cast<unsigned int>(end_result)
        );
        release_slot(slot);
        return false;
    }
    if (!slot.dlss_timing_initialized) {
        slot.dlss_timing_initialized = true;
        D3D12_QUERY_HEAP_DESC query_desc{};
        query_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        query_desc.Count = 6U;
        D3D12_HEAP_PROPERTIES readback_heap{};
        readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
        readback_heap.CreationNodeMask = 1U;
        readback_heap.VisibleNodeMask = 1U;
        D3D12_RESOURCE_DESC readback_desc{};
        readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        readback_desc.Width = sizeof(std::uint64_t) * 6U;
        readback_desc.Height = 1U;
        readback_desc.DepthOrArraySize = 1U;
        readback_desc.MipLevels = 1U;
        readback_desc.SampleDesc.Count = 1U;
        readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const auto query_result = device.device12->CreateQueryHeap(
            &query_desc, IID_PPV_ARGS(&slot.dlss_timing_heap)
        );
        const auto readback_result = FAILED(query_result)
            ? query_result
            : device.device12->CreateCommittedResource(
                &readback_heap,
                D3D12_HEAP_FLAG_NONE,
                &readback_desc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(&slot.dlss_timing_readback)
            );
        if (FAILED(readback_result)) {
            release(slot.dlss_timing_readback);
            release(slot.dlss_timing_heap);
            trace_event(
                "D3D12 DLSS timing resources unavailable hr=0x%08X",
                static_cast<unsigned int>(readback_result)
            );
        }
    }
    // Matching textures may still be in use by queued work: never touch them.
    if (textures_ready) return true;
    // Disabled groups must not retain stale textures behind newly written
    // geometry metadata; re-enabling must allocate for the current dimensions.
    if (!nr_enabled || nr_in_place) {
        release_shared_texture(textures.nr_color);
        release_shared_texture(textures.nr_depth);
        release_shared_texture(textures.nr_motion_vectors);
    }
    if (!peripheral_enabled) {
        release_shared_texture(textures.peripheral_color);
        release_shared_texture(textures.peripheral_depth);
        release_shared_texture(textures.peripheral_motion_vectors);
        release_shared_texture(textures.peripheral_output);
    }
    if (textures.native_sr) {
        release_shared_texture(textures.output);
        release_shared_texture(textures.motion_vectors);
        release_shared_texture(textures.depth);
        release_shared_texture(textures.color);
    }
    if ((!textures.native_sr && (!create_shared_texture(device, "color",
            crop.input_width, crop.input_height, color_format,
            nr_in_place ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE, textures.color) ||
        !create_shared_texture(device, "depth",
            crop.input_width, crop.input_height, DXGI_FORMAT_R32_FLOAT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.depth) ||
        !create_shared_texture(device, "motion vectors",
            sr_motion_width, sr_motion_height, motion_format,
            D3D12_RESOURCE_FLAG_NONE, textures.motion_vectors) ||
        !create_shared_texture(device, "output",
            crop.output_width, crop.output_height, output_format,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.output))) ||
        (peripheral_enabled && (
            !create_shared_texture(device, "peripheral DLAA color",
                peripheral_render_width, peripheral_render_height, color_format,
                D3D12_RESOURCE_FLAG_NONE, textures.peripheral_color) ||
            !create_shared_texture(device, "peripheral DLAA depth",
                peripheral_render_width, peripheral_render_height,
                DXGI_FORMAT_R32_FLOAT,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                textures.peripheral_depth) ||
            !create_shared_texture(device, "peripheral DLAA motion vectors",
                peripheral_motion_width, peripheral_motion_height, motion_format,
                D3D12_RESOURCE_FLAG_NONE, textures.peripheral_motion_vectors) ||
            !create_shared_texture(device, "peripheral DLAA output",
                peripheral_output_width, peripheral_output_height, output_format,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                textures.peripheral_output)
        )) ||
        (nr_enabled && !nr_in_place && (
            !create_shared_texture(device, "NR composited color",
                output_width, output_height, nr_before ? color_format : output_format,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.nr_color) ||
            !create_shared_texture(device, "NR depth",
                render_width, render_height, DXGI_FORMAT_R32_FLOAT,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.nr_depth) ||
            !create_shared_texture(device, "NR motion vectors",
                motion_width, motion_height, motion_format,
                D3D12_RESOURCE_FLAG_NONE, textures.nr_motion_vectors)
        ))) {
        release_textures(textures);
        return false;
    }
    textures.input_width = crop.input_width;
    textures.input_height = crop.input_height;
    textures.output_width = crop.output_width;
    textures.output_height = crop.output_height;
    textures.sr_motion_width = sr_motion_width; textures.sr_motion_height = sr_motion_height;
    textures.peripheral_render_width = peripheral_render_width;
    textures.peripheral_render_height = peripheral_render_height;
    textures.peripheral_output_width = peripheral_output_width;
    textures.peripheral_output_height = peripheral_output_height;
    textures.peripheral_motion_width = peripheral_motion_width;
    textures.peripheral_motion_height = peripheral_motion_height;
    textures.peripheral_enabled = peripheral_enabled;
    textures.nr_before = nr_before;
    textures.nr_in_place = nr_in_place;
    textures.nr_input_width = render_width;
    textures.nr_input_height = render_height;
    textures.nr_output_width = output_width;
    textures.nr_output_height = output_height;
    textures.nr_motion_width = motion_width;
    textures.nr_motion_height = motion_height;
    textures.color_format = color_format;
    textures.motion_format = motion_format;
    textures.output_format = output_format;
    return true;
}


[[nodiscard]] HRESULT cached_depth_srv(TransportDevice& device, ID3D11Resource* const depth,
    const D3D11_SHADER_RESOURCE_VIEW_DESC& desc, ID3D11ShaderResourceView*& srv) noexcept {
    for (auto& cached : device.depth_source_views) {
        if (cached.srv && cached.source == depth && cached.format == desc.Format) {
            srv = cached.srv; srv->AddRef(); return S_OK;
        }
    }
    const auto result = device.device11->CreateShaderResourceView(depth, &desc, &srv);
    if (FAILED(result)) return result;
    auto& slot = device.depth_source_views[device.next_depth_source_view++ % device.depth_source_views.size()];
    release(slot.srv);
    slot = {depth, desc.Format, srv};
    srv->AddRef();
    return result;
}

[[nodiscard]] HRESULT cached_shared_uav(TransportDevice& device, SharedTexture& texture,
    const D3D11_UNORDERED_ACCESS_VIEW_DESC& desc, ID3D11UnorderedAccessView*& uav) noexcept {
    if (!texture.uav11) {
        const auto result = device.device11->CreateUnorderedAccessView(texture.texture11, &desc, &texture.uav11);
        if (FAILED(result)) return result;
    }
    uav = texture.uav11; uav->AddRef();
    return S_OK;
}

[[nodiscard]] bool convert_depth_crop(
    TransportDevice& device,
    ID3D11DeviceContext* const context,
    ID3D11Resource* const depth,
    const DXGI_FORMAT source_format,
    const std::uint32_t source_x,
    const std::uint32_t source_y,
    const std::uint32_t width,
    const std::uint32_t height,
    SharedTexture& destination
) noexcept {
    const auto srv_format = depth_srv_format(source_format);
    const auto fail=[&](const char* stage,HRESULT hr) {
        static std::uint64_t failures{};const auto n=++failures;
        if(n<=8 || (n&(n-1))==0) {
            D3D11_TEXTURE2D_DESC desc{};ID3D11Texture2D* texture{};
            if(SUCCEEDED(depth->QueryInterface(IID_PPV_ARGS(&texture)))){texture->GetDesc(&desc);texture->Release();}
            trace_event("DX11 depth conversion failed stage=%s hr=0x%08X sourceFormat=%u srvFormat=%u texture=%ux%u bind=0x%X misc=0x%X samples=%u array=%u crop=%u,%u %ux%u count=%llu",
                stage,static_cast<unsigned>(hr),static_cast<unsigned>(source_format),static_cast<unsigned>(srv_format),
                desc.Width,desc.Height,desc.BindFlags,desc.MiscFlags,desc.SampleDesc.Count,desc.ArraySize,source_x,source_y,width,height,n);
        }
        return false;
    };
    if (srv_format == DXGI_FORMAT_UNKNOWN) return fail("unsupported source format",E_INVALIDARG);
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = srv_format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = 1U;
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
    uav_desc.Format = DXGI_FORMAT_R32_FLOAT;
    uav_desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    ID3D11ShaderResourceView* srv{};
    ID3D11UnorderedAccessView* uav{};
    const auto srv_result=cached_depth_srv(device, depth, srv_desc, srv);
    if(FAILED(srv_result))return fail("create depth SRV",srv_result);
    const auto uav_result=cached_shared_uav(device, destination, uav_desc, uav);
    if (FAILED(uav_result)) {
        release(uav);
        release(srv);
        return fail("create shared depth UAV",uav_result);
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto map_result=context->Map(device.depth_constants, 0U,D3D11_MAP_WRITE_DISCARD, 0U, &mapped);
    if (FAILED(map_result)) {
        release(uav);
        release(srv);
        return fail("map depth constants",map_result);
    }
    const std::uint32_t constants[4]{
        source_x, source_y, width, height
    };
    std::memcpy(mapped.pData, constants, sizeof(constants));
    context->Unmap(device.depth_constants, 0U);

    D3D11WriteBindingsScope write_bindings(context);
    ID3D11ComputeShader* old_shader{};
    ID3D11ShaderResourceView* old_srv{};
    ID3D11UnorderedAccessView* old_uav{};
    ID3D11Buffer* old_buffer{};
    context->CSGetShader(&old_shader, nullptr, nullptr);
    context->CSGetShaderResources(0U, 1U, &old_srv);
    context->CSGetUnorderedAccessViews(0U, 1U, &old_uav);
    context->CSGetConstantBuffers(0U, 1U, &old_buffer);
    context->CSSetShader(device.depth_shader, nullptr, 0U);
    context->CSSetShaderResources(0U, 1U, &srv);
    context->CSSetUnorderedAccessViews(0U, 1U, &uav, nullptr);
    context->CSSetConstantBuffers(0U, 1U, &device.depth_constants);
    context->Dispatch(
        (width + 15U) / 16U,
        (height + 15U) / 16U,
        1U
    );
    ID3D11ShaderResourceView* null_srv{};
    ID3D11UnorderedAccessView* null_uav{};
    ID3D11Buffer* null_buffer{};
    context->CSSetShaderResources(0U, 1U, &null_srv);
    context->CSSetUnorderedAccessViews(0U, 1U, &null_uav, nullptr);
    context->CSSetConstantBuffers(0U, 1U, &null_buffer);
    context->CSSetShader(old_shader, nullptr, 0U);
    context->CSSetShaderResources(0U, 1U, &old_srv);
    const UINT keep_counter = static_cast<UINT>(-1);
    context->CSSetUnorderedAccessViews(0U, 1U, &old_uav, &keep_counter);
    context->CSSetConstantBuffers(0U, 1U, &old_buffer);
    release(old_buffer);
    release(old_uav);
    release(old_srv);
    release(old_shader);
    release(uav);
    release(srv);
    return true;
}

void transition(
    ID3D12GraphicsCommandList* const list,
    ID3D12Resource* const resource,
    const D3D12_RESOURCE_STATES before,
    const D3D12_RESOURCE_STATES after
) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    list->ResourceBarrier(1U, &barrier);
}

void resolve_timing(
    ID3D11DeviceContext* const context,
    TransportSlot& slot
) noexcept {
    if (!slot.timing_pending) return;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
    std::uint64_t begin{};
    std::uint64_t end{};
    constexpr UINT no_flush = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    if (context->GetData(slot.timing_disjoint, &disjoint, sizeof(disjoint), no_flush) != S_OK ||
        context->GetData(slot.timing_begin, &begin, sizeof(begin), no_flush) != S_OK ||
        context->GetData(slot.timing_end, &end, sizeof(end), no_flush) != S_OK) {
        return;
    }
    slot.timing_pending = false;
    if (!disjoint.Disjoint && disjoint.Frequency != 0U && end >= begin) {
        const auto milliseconds = static_cast<float>(
            static_cast<double>(end - begin) * 1000.0 /
            static_cast<double>(disjoint.Frequency)
        );
        diagnostic_note_transport_gpu_time(milliseconds);
        diagnostic_note_pipeline_gpu_time(DiagnosticApi::d3d11, milliseconds, slot.nr_before);
    }
}

void resolve_dlss_timing(
    const TransportDevice& device,
    TransportSlot& slot
) noexcept {
    if (!slot.dlss_timing_pending ||
        slot.dlss_timing_readback == nullptr ||
        device.timestamp_frequency == 0U) {
        return;
    }
    const auto query_count = (std::max)(slot.dlss_timing_query_count, 2U);
    const D3D12_RANGE read_range{
        0U, sizeof(std::uint64_t) * query_count
    };
    void* mapped{};
    if (FAILED(slot.dlss_timing_readback->Map(0U, &read_range, &mapped)) ||
        mapped == nullptr) {
        return;
    }
    const auto* const timestamps = static_cast<const std::uint64_t*>(mapped);
    const auto begin = timestamps[0U];
    const auto sr_end = timestamps[1U];
    const bool has_peripheral = slot.dlss_peripheral_timing_recorded &&
        query_count >= 4U;
    const auto peripheral_begin = has_peripheral ? timestamps[2U] : 0U;
    const auto peripheral_end = has_peripheral ? timestamps[3U] : 0U;
    const auto nr_query_base = slot.nr_before || has_peripheral ? 4U : 2U;
    const bool has_nr = query_count >= nr_query_base + 2U;
    const auto nr_begin = has_nr ? timestamps[nr_query_base] : 0U;
    const auto nr_end = has_nr ? timestamps[nr_query_base + 1U] : 0U;
    const bool nr_foveated = slot.dlss_nr_timing_foveated;
    const D3D12_RANGE written_range{0U, 0U};
    slot.dlss_timing_readback->Unmap(0U, &written_range);
    slot.dlss_timing_pending = false;
    slot.dlss_timing_query_count = 0U;
    slot.dlss_peripheral_timing_recorded = false;
    if (sr_end >= begin) {
        const auto milliseconds = static_cast<float>(
            static_cast<double>(sr_end - begin) * 1000.0 /
            static_cast<double>(device.timestamp_frequency)
        );
        diagnostic_note_foveated_dlss_gpu_time(milliseconds);
    }
    if (has_peripheral && peripheral_end >= peripheral_begin) {
        const auto milliseconds = static_cast<float>(
            static_cast<double>(peripheral_end - peripheral_begin) * 1000.0 /
            static_cast<double>(device.timestamp_frequency)
        );
        diagnostic_note_peripheral_dlaa_gpu_time(
            DiagnosticApi::d3d11, milliseconds
        );
    }
    if (has_nr && nr_end >= nr_begin) {
        const auto milliseconds = static_cast<float>(
            static_cast<double>(nr_end - nr_begin) * 1000.0 /
            static_cast<double>(device.timestamp_frequency)
        );
        diagnostic_note_dlss_nr_gpu_time(
            DiagnosticApi::d3d11, milliseconds, nr_foveated, slot.nr_before
        );
    }
}

struct TimingScope {
    ID3D11DeviceContext* context{};
    TransportSlot* slot{};
    bool active{};

    TimingScope(ID3D11DeviceContext* const in_context, TransportSlot& in_slot)
        : context(in_context), slot(&in_slot),
          active(!in_slot.timing_pending && diagnostic_should_sample_gpu_time(
              DiagnosticGpuTiming::transport_total
          )) {
        if (!active) return;
        context->Begin(slot->timing_disjoint);
        context->End(slot->timing_begin);
    }

    void finish() noexcept {
        if (!active) return;
        context->End(slot->timing_end);
        context->End(slot->timing_disjoint);
        slot->timing_pending = true;
        active = false;
    }

    ~TimingScope() { finish(); }
};

[[nodiscard]] bool reject_transport(
    const D3D11TransportStatus status
) noexcept {
    diagnostic_note_d3d11_transport_status(status);
    static std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(D3D11TransportStatus::compositing_failed) + 1U> failures{};
    const auto count = ++failures[static_cast<std::size_t>(status)];
    if (count <= 8U || (count & (count - 1U)) == 0U)
        trace_event("DX11 transport rejected: %s count=%llu", d3d11_transport_status_name(status), count);
    return false;
}

[[nodiscard]] bool wait_for_value(TransportDevice& device,
    ID3D11DeviceContext* context, const std::uint64_t done_value) noexcept {
    if (!done_value) return true;
    auto completed = device.fence12->GetCompletedValue();
    if (completed == UINT64_MAX) return false; // Device removed.
    if (completed >= done_value) return true;

    // The ring limits overlapping work, not which frames receive NR/SR.
    // Flush the DX11 signals that the private DX12 queue is waiting on before
    // waiting on the CPU, otherwise buffered DX11 commands can deadlock us.
    context->Flush();
    if (!device.slot_ready_event)
        device.slot_ready_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!device.slot_ready_event || FAILED(device.fence12->SetEventOnCompletion(
            done_value, device.slot_ready_event))) return false;
    const auto start = GetTickCount64();
    constexpr DWORD timeout_ms = 1000U;
    bool ready{};
    for (;;) {
        completed = device.fence12->GetCompletedValue();
        if (completed == UINT64_MAX) break;
        if (completed >= done_value) { ready = true; break; }
        const auto elapsed = GetTickCount64() - start;
        if (elapsed >= timeout_ms) break;
        // Check the fence after every wake: a previously timed-out registration
        // may also signal this reusable event. Never reset an in-flight allocator.
        if (WaitForSingleObject(device.slot_ready_event,
                timeout_ms - static_cast<DWORD>(elapsed)) != WAIT_OBJECT_0) break;
    }
    const auto count = ++device.slot_waits;
    if (!ready || count <= 8U || (count & (count - 1U)) == 0U)
        trace_event("DX11 transport slot wait ready=%s elapsedMs=%llu target=%llu completed=%llu waits=%llu",
            ready ? "yes" : "no", GetTickCount64() - start, done_value, completed, count);
    return ready;
}

[[nodiscard]] bool wait_for_slot(TransportDevice& device,
    ID3D11DeviceContext* context, const TransportSlot& slot) noexcept {
    return wait_for_value(device, context, slot.done_value);
}

// After a frame whose D3D11 wait was not queued (or whose Signal failed), fence
// the queue again and wait on the CPU before D3D11 touches the shared textures.
[[nodiscard]] bool wait_for_transport_idle(TransportDevice& device,
    ID3D11DeviceContext* context) noexcept {
    const auto target = device.next_fence_value++;
    if (FAILED(device.queue12->Signal(device.fence12, target))) return false;
    return wait_for_value(device, context, target);
}

[[nodiscard]] bool recover_init_contract(
    const D3D11TransportNgx& ngx
) noexcept {
    if (init_contract.valid) return true;
    if (ngx.get_application_id == nullptr || ngx.get_api_version == nullptr) {
        return false;
    }

    const auto application_id = ngx.get_application_id();
    const auto sdk_version = ngx.get_api_version();
    if (application_id == 0U || sdk_version == 0U) return false;

    std::array<wchar_t, MAX_PATH> executable_path{};
    const auto length = GetModuleFileNameW(
        nullptr,
        executable_path.data(),
        static_cast<DWORD>(executable_path.size())
    );
    if (length == 0U || length >= executable_path.size()) return false;
    std::wstring executable_directory(executable_path.data(), length);
    const auto separator = executable_directory.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return false;

    init_contract.application_id = application_id;
    init_contract.application_data_path.assign(
        executable_directory.data(), separator
    );
    init_contract.feature_common_info = nullptr;
    init_contract.sdk_version = sdk_version;
    init_contract.valid = true;
    trace_event(
        "Recovered NGX init contract app=%llu sdk=%u path=%ls",
        application_id,
        sdk_version,
        init_contract.application_data_path.c_str()
    );
    return true;
}

#include "dcs_transport_exposure.inc"

void mirror_transport_parameters(
    NgxParameters* const destination,
    const NgxParameters* const source,
    const DlssFrameContract& contract
) noexcept {
    destination->Set("DLSS.Feature.Create.Flags", contract.create_flags);
    destination->Set("PerfQualityValue", contract.perf_quality);
    destination->Set("Jitter.Offset.X", contract.jitter_x);
    destination->Set("Jitter.Offset.Y", contract.jitter_y);
    destination->Set("MV.Scale.X", contract.motion_vector_scale_x);
    destination->Set("MV.Scale.Y", contract.motion_vector_scale_y);
    destination->Set("Pre.Exposure", contract.pre_exposure);
    destination->Set("Exposure.Scale", contract.exposure_scale);
    destination->Set("Sharpness", get_float(source, "Sharpness"));
    destination->Set("CreationNodeMask", 1U);
    destination->Set("VisibilityNodeMask", 1U);
    destination->Set("RTXValue", 0);
    destination->Set(
        "ExposureTexture", static_cast<ID3D12Resource*>(nullptr)
    );

    constexpr std::array<const char*, 6U> preset_names{
        "DLSS.Hint.Render.Preset.DLAA",
        "DLSS.Hint.Render.Preset.Quality",
        "DLSS.Hint.Render.Preset.Balanced",
        "DLSS.Hint.Render.Preset.Performance",
        "DLSS.Hint.Render.Preset.UltraPerformance",
        "DLSS.Hint.Render.Preset.UltraQuality",
    };
    for (const auto* const name : preset_names) {
        int signed_value{};
        if (source != nullptr &&
            ngx_succeeded(source->Get(name, &signed_value))) {
            destination->Set(name, signed_value);
            continue;
        }
        unsigned int unsigned_value{};
        if (source != nullptr &&
            ngx_succeeded(source->Get(name, &unsigned_value))) {
            destination->Set(name, unsigned_value);
        }
    }
}

}  // namespace

#include "dcs_transport_prewarm.inc"
#include "dcs_transport_worker.inc"

void remember_d3d11_ngx_init(
    const unsigned long long application_id,
    const wchar_t* const application_data_path,
    const void* const feature_common_info,
    const std::uint32_t sdk_version
) noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    std::lock_guard lock(transport_mutex);
    init_contract.application_id = application_id;
    init_contract.application_data_path = application_data_path == nullptr
        ? std::wstring{}
        : std::wstring{application_data_path};
    init_contract.feature_common_info = feature_common_info;
    init_contract.sdk_version = sdk_version;
    init_contract.valid = true;
}

bool evaluate_d3d11_via_d3d12(
    ID3D11DeviceContext* const context,
    const NgxHandle* const game_handle,
    const NgxParameters* const parameters,
    const Settings& dcs_input_settings,
    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* const native
) noexcept {
    // The core can forward private DX12 work into hooked public DLSS exports.
    // Those calls are not new game frames: recursively processing one would
    // re-enter the backend while its non-recursive view mutex is held.
    dcs_transport_worker_drain(); // DCS Control (A1): the previous frame's private work has been submitted
    D3D12NgxInterceptionScope private_dx12_scope;
    // DCS Control: once DLSS 5 has stopped for the session (dcs_nr_failure_latch.hpp) the transport runs SR only:
    // the same private SR feature and textures, no NR pass, as with DLSS 5 off.
    Settings dcs_sr_only{};
    const bool dcs_nr_stopped = dcs_input_settings.nr_enabled && !dcs_input_settings.dcs_nr_suppressed &&
        dcs_nr_failure_latch().active();
    if (dcs_nr_stopped) { dcs_sr_only = dcs_input_settings; dcs_sr_only.dcs_nr_suppressed = true; }
    const Settings& settings = dcs_nr_stopped ? dcs_sr_only : dcs_input_settings;
    result = 0xBAD00005U;
    if ((!settings.enabled && !settings.nr_enabled) || context == nullptr ||
        game_handle == nullptr ||
        parameters == nullptr) {
        return reject_transport(D3D11TransportStatus::unsupported_context);
    }
    const auto view_id = static_cast<DlssViewId>(
        reinterpret_cast<std::uintptr_t>(game_handle)
    );
    struct NrTransportAttempt {
        const Settings& settings;
        DlssViewId view_id;
        bool attempted{};
        ~NrTransportAttempt() {
            if (!attempted && settings.nr_enabled) {
                skip_dlss_nr_history(view_id);
                note_dlss_nr_skipped(DlssNrRoute::d3d11_transport, settings,
                    "DX12 Transport preparation rejected; see transport status");
            }
        }
    } nr_attempt{settings, view_id};
    // DCS Control: whichever way this frame ends without a submitted private SR evaluation, the next one resets.
    struct SrHistoryGuard {
        DlssViewId view_id;
        bool evaluated{};
        ~SrHistoryGuard() {
            if (evaluated) return;
            skip_d3d12_history(view_id);
            skip_d3d12_history(peripheral_dlaa_view_id(view_id));
        }
    } sr_history{view_id};
    // DCS VR Control: SR only (the caller holds NR off and has reset its history).
    if (settings.dcs_nr_suppressed) nr_attempt.attempted = true;
    auto transport_settings = settings;
    if (!transport_settings.enabled && transport_settings.nr_enabled) {
        // NR-only mode still runs the game's SR feature through transport.
        // Use a full-frame SR crop; NR follows its selected processing order.
        transport_settings.enabled = true;
        transport_settings.width = 1.0F;
        transport_settings.height = 1.0F;
        transport_settings.x_offset = 0.0F;
        transport_settings.height_offset = 0.0F;
        transport_settings.roundness = 0.0F;
        transport_settings.transition_width = 0.0F;
        transport_settings.alignment_border_enabled = false;
    }
    auto effective_settings = settings_for_view(
        transport_settings,
        view_id
    );
    auto nr_settings = settings_for_view(settings, view_id);
    if (ngx.runtime_module == nullptr || ngx.init_ext == nullptr ||
        ngx.allocate_parameters == nullptr ||
        ngx.shutdown == nullptr ||
        ngx.backend.create_feature == nullptr ||
        ngx.backend.evaluate_feature == nullptr ||
        ngx.backend.release_feature == nullptr) {
        const auto sequence = ngx_callback_failure_sequence.fetch_add(
            1U, std::memory_order_relaxed
        );
        if (sequence < 8U || sequence % 300U == 0U) {
            trace_event(
                "Private D3D12 NGX callbacks missing seq=%llu module=%p "
                "initExt=%p allocate=%p create=%p evaluate=%p release=%p "
                "shutdown=%p",
                static_cast<unsigned long long>(sequence),
                ngx.runtime_module,
                reinterpret_cast<void*>(ngx.init_ext),
                reinterpret_cast<void*>(ngx.allocate_parameters),
                reinterpret_cast<void*>(ngx.backend.create_feature),
                reinterpret_cast<void*>(ngx.backend.evaluate_feature),
                reinterpret_cast<void*>(ngx.backend.release_feature),
                reinterpret_cast<void*>(ngx.shutdown)
            );
        }
        return reject_transport(D3D11TransportStatus::missing_callbacks);
    }

    auto* const color = get_resource(parameters, "Color");
    auto* const depth = get_resource(parameters, "Depth");
    auto* const motion = get_resource(parameters, "MotionVectors");
    auto* const output = get_resource(parameters, "Output");
    if (color == nullptr || depth == nullptr || motion == nullptr ||
        output == nullptr) {
        return reject_transport(D3D11TransportStatus::missing_resources);
    }

    ID3D11Texture2D* color_texture{};
    ID3D11Texture2D* depth_texture{};
    ID3D11Texture2D* motion_texture{};
    ID3D11Texture2D* output_texture{};
    if (FAILED(color->QueryInterface(IID_PPV_ARGS(&color_texture))) ||
        FAILED(depth->QueryInterface(IID_PPV_ARGS(&depth_texture))) ||
        FAILED(motion->QueryInterface(IID_PPV_ARGS(&motion_texture))) ||
        FAILED(output->QueryInterface(IID_PPV_ARGS(&output_texture)))) {
        release(output_texture); release(motion_texture);
        release(depth_texture); release(color_texture);
        return reject_transport(D3D11TransportStatus::unsupported_resources);
    }
    D3D11_TEXTURE2D_DESC color_desc{}, depth_desc{}, motion_desc{}, output_desc{};
    color_texture->GetDesc(&color_desc);
    depth_texture->GetDesc(&depth_desc);
    motion_texture->GetDesc(&motion_desc);
    output_texture->GetDesc(&output_desc);
    release(output_texture); release(motion_texture);
    release(depth_texture); release(color_texture);

    const auto width = get_ui(parameters, "Width");
    const auto height = get_ui(parameters, "Height");
    const auto out_width = get_ui(parameters, "OutWidth");
    const auto out_height = get_ui(parameters, "OutHeight");
    auto render_width = get_ui(parameters, "DLSS.Render.Subrect.Dimensions.Width");
    auto render_height = get_ui(parameters, "DLSS.Render.Subrect.Dimensions.Height");
    if (render_width == 0U) render_width = width;
    if (render_height == 0U) render_height = height;
    const auto peripheral_dimensions = peripheral_dlaa_dimensions(
        render_width,
        render_height,
        settings.peripheral_dlaa_scale
    );
    const auto color_x = get_ui(parameters, "DLSS.Input.Color.Subrect.Base.X");
    const auto color_y = get_ui(parameters, "DLSS.Input.Color.Subrect.Base.Y");
    const auto depth_x = get_ui(parameters, "DLSS.Input.Depth.Subrect.Base.X");
    const auto depth_y = get_ui(parameters, "DLSS.Input.Depth.Subrect.Base.Y");
    const auto mv_x = get_ui(parameters, "DLSS.Input.MV.Subrect.Base.X");
    const auto mv_y = get_ui(parameters, "DLSS.Input.MV.Subrect.Base.Y");
    const auto output_x = get_ui(parameters, "DLSS.Output.Subrect.Base.X");
    const auto output_y = get_ui(parameters, "DLSS.Output.Subrect.Base.Y");
    CropGeometry crop{};
    bool gaze_reset{};
    FoveationCenter nr_center{};
    if (render_width == 0U || render_height == 0U || out_width == 0U ||
        out_height == 0U || color_desc.SampleDesc.Count != 1U ||
        depth_desc.SampleDesc.Count != 1U || motion_desc.SampleDesc.Count != 1U ||
        output_desc.SampleDesc.Count != 1U ||
        !in_bounds(color_x, render_width, color_desc.Width) ||
        !in_bounds(color_y, render_height, color_desc.Height) ||
        !in_bounds(depth_x, render_width, depth_desc.Width) ||
        !in_bounds(depth_y, render_height, depth_desc.Height) ||
        !(settings.enabled ? calculate_coordinated_crop(
            transport_settings, view_id, output,
            render_width, render_height, out_width, out_height,
            output_x, output_y, crop, gaze_reset, nullptr, &nr_center
        ) : calculate_crop(transport_settings, render_width, render_height,
            out_width, out_height, output_x, output_y, crop)) ||
        crop.output_width < 32U || crop.output_height < 32U) {
        const bool unsupported_samples = color_desc.SampleDesc.Count != 1U ||
            depth_desc.SampleDesc.Count != 1U ||
            motion_desc.SampleDesc.Count != 1U ||
            output_desc.SampleDesc.Count != 1U;
        return reject_transport(
            unsupported_samples
                ? D3D11TransportStatus::unsupported_resources
                : D3D11TransportStatus::invalid_dimensions
        );
    }
    if (settings.enabled && uses_coordinated_center(transport_settings)) {
        const auto offsets = foveation_offsets_from_geometry(
            crop, render_width, render_height
        );
        effective_settings.x_offset = offsets.x;
        effective_settings.height_offset = offsets.y;
        apply_next_jump_preview(effective_settings, view_id);
    }

    bool has_nr_center{}, nr_gaze_reset{};
    if (settings.nr_enabled && settings.nr_foveated) {
        if (settings.enabled) {
            has_nr_center = true;
            nr_gaze_reset = gaze_reset;
        } else {
            has_nr_center = calculate_coordinated_center(settings, view_id, output,
                render_width, render_height, out_width, out_height,
                output_x, output_y, nr_center, nr_gaze_reset);
            if (!has_nr_center) return reject_transport(D3D11TransportStatus::invalid_dimensions);
        }
    }

    const auto create_flags = get_integer_bits(parameters, "DLSS.Feature.Create.Flags");
    const bool mv_low_res = (create_flags & dlss_feature_flag_mv_low_res) != 0U;
    diagnostic_note_motion_vectors(
        DiagnosticApi::d3d11,
        motion_desc.Width,
        motion_desc.Height,
        mv_low_res
            ? MotionVectorSpace::input
            : MotionVectorSpace::output
    );

    const auto reconstruction = supersampled_crop(crop,
        settings.enabled ? settings.center_supersampling : 1.0F);

    const auto mv_crop_x = mv_low_res
        ? crop.input_base_x
        : crop.output_base_x - output_x;
    const auto mv_crop_y = mv_low_res
        ? crop.input_base_y
        : crop.output_base_y - output_y;
    const auto mv_width = mv_low_res ? crop.input_width : crop.output_width;
    const auto mv_height = mv_low_res ? crop.input_height : crop.output_height;
    const auto nr_motion_width = mv_low_res ? render_width : out_width;
    const auto nr_motion_height = mv_low_res ? render_height : out_height;
    const bool nr_before = settings.nr_enabled &&
        settings.nr_processing_order == NrProcessingOrder::before_upscaling;
    // NR-only after upscaling needs no private SR feature: the game's own DX11
    // evaluation produces the upscaled output that NR consumes. That holds for the
    // whole view and for an independent NR region (NrFoveated without
    // NrUseSrFoveation, e.g. the centre of a Quad Views focus view): the NR stage
    // below copies only that region and writes back its feathered result.
    const bool native_sr = native != nullptr && native->invoke != nullptr && !settings.enabled &&
        settings.nr_enabled && (!settings.nr_foveated || !settings.nr_use_sr_foveation) &&
        !settings.peripheral_dlaa_enabled &&
        settings.nr_processing_order != NrProcessingOrder::before_upscaling;
    const auto nr_processing_width = nr_before ? render_width : out_width;
    const auto nr_processing_height = nr_before ? render_height : out_height;
    DlssNrGeometry nr_geometry{};
    if (settings.nr_enabled && !calculate_dlss_nr_geometry(
            nr_settings,
            nr_processing_width,
            nr_processing_height,
            nr_geometry,
            has_nr_center ? &nr_center : nullptr
        )) {
        return reject_transport(D3D11TransportStatus::invalid_dimensions);
    }
    // Transport the complete render color and matching guides before SR.
    if (nr_before) nr_geometry = {0U, 0U, render_width, render_height, 0U, 0U};
    const auto nr_depth_x = settings.nr_enabled
        ? scale_range(nr_geometry.base_x, nr_geometry.width, render_width, nr_processing_width)
        : ScaledRange{};
    const auto nr_depth_y = settings.nr_enabled
        ? scale_range(nr_geometry.base_y, nr_geometry.height, render_height, nr_processing_height)
        : ScaledRange{};
    const auto nr_mv_region_x = settings.nr_enabled
        ? scale_range(
            nr_geometry.base_x,
            nr_geometry.width,
            nr_motion_width,
            nr_processing_width
        )
        : ScaledRange{};
    const auto nr_mv_region_y = settings.nr_enabled
        ? scale_range(
            nr_geometry.base_y,
            nr_geometry.height,
            nr_motion_height,
            nr_processing_height
        )
        : ScaledRange{};
    // Rounding makes these extents vary by a pixel as foveated NR follows
    // gaze. Size the shared guides by position-independent bounds; recreating
    // them every frame churns kernel allocations.
    const auto nr_depth_capacity_x = settings.nr_enabled
        ? scaled_capacity(nr_geometry.width, render_width, nr_processing_width) : 0U;
    const auto nr_depth_capacity_y = settings.nr_enabled
        ? scaled_capacity(nr_geometry.height, render_height, nr_processing_height) : 0U;
    const auto nr_mv_capacity_x = settings.nr_enabled
        ? scaled_capacity(nr_geometry.width, nr_motion_width, nr_processing_width) : 0U;
    const auto nr_mv_capacity_y = settings.nr_enabled
        ? scaled_capacity(nr_geometry.height, nr_motion_height, nr_processing_height) : 0U;
    // DCS VR Control: NR before upscaling in place on the SR input. Only when the
    // SR input copies are byte-for-byte NR's inputs: the whole render colour,
    // the same depth region and the same motion region (same texture extents).
    const bool nr_in_place = nr_before && !native_sr && !settings.peripheral_dlaa_enabled &&
        reconstruction.input_width == crop.input_width && reconstruction.input_height == crop.input_height &&
        crop.input_base_x == 0U && crop.input_base_y == 0U &&
        crop.input_width == render_width && crop.input_height == render_height &&
        nr_depth_x.base == 0U && nr_depth_y.base == 0U &&
        nr_depth_x.extent == render_width && nr_depth_y.extent == render_height &&
        mv_crop_x == nr_mv_region_x.base && mv_crop_y == nr_mv_region_y.base &&
        mv_width == nr_mv_region_x.extent && mv_height == nr_mv_region_y.extent &&
        mv_width == nr_motion_width && mv_height == nr_motion_height;
    if (!in_bounds(mv_x + mv_crop_x, mv_width, motion_desc.Width) ||
        !in_bounds(mv_y + mv_crop_y, mv_height, motion_desc.Height) ||
        (settings.peripheral_dlaa_enabled && (
            !in_bounds(mv_x, nr_motion_width, motion_desc.Width) ||
            !in_bounds(mv_y, nr_motion_height, motion_desc.Height)
        )) ||
        (settings.nr_enabled && (
            !in_bounds(
                mv_x + nr_mv_region_x.base,
                nr_mv_region_x.extent,
                motion_desc.Width
            ) ||
            !in_bounds(
                mv_y + nr_mv_region_y.base,
                nr_mv_region_y.extent,
                motion_desc.Height
            ) ||
            !in_bounds(
                output_x + nr_geometry.base_x,
                nr_geometry.width,
                output_desc.Width
            ) ||
            !in_bounds(
                output_y + nr_geometry.base_y,
                nr_geometry.height,
                output_desc.Height
            )
        ))) {
        return reject_transport(
            D3D11TransportStatus::unsupported_motion_vectors
        );
    }
    note_stereo_view_geometry(
        view_id,
        render_width,
        render_height,
        out_width,
        out_height,
        crop
    );

    DlssFrameContract contract{};
    contract.view_id = view_id;
    contract.render_width = render_width;
    contract.render_height = render_height;
    contract.output_width = out_width;
    contract.output_height = out_height;
    contract.color_base_x = color_x;
    contract.color_base_y = color_y;
    contract.depth_base_x = depth_x;
    contract.depth_base_y = depth_y;
    contract.mv_base_x = mv_x;
    contract.mv_base_y = mv_y;
    contract.output_base_x = output_x;
    contract.output_base_y = output_y;
    contract.motion_vectors_low_res = mv_low_res;
    contract.depth_inverted =
        (create_flags & dlss_feature_flag_depth_inverted) != 0U;
    const bool dcs_game_reset = get_int(parameters, "Reset") != 0; // DCS Control
    contract.reset = dcs_game_reset || gaze_reset;
    contract.preserve_history_on_crop_move =
        uses_coordinated_center(transport_settings);
    contract.create_flags = create_flags;
    contract.perf_quality = get_ui(parameters, "PerfQualityValue");
    contract.jitter_x = get_float(parameters, "Jitter.Offset.X");
    contract.jitter_y = get_float(parameters, "Jitter.Offset.Y");
    contract.motion_vector_scale_x = get_float(parameters, "MV.Scale.X", 1.0F);
    contract.motion_vector_scale_y = get_float(parameters, "MV.Scale.Y", 1.0F);
    // DCS Control: the NGX names (DLSS.*); upstream read only the unprefixed ones, so the values were always 1.
    contract.pre_exposure = dcs_exposure_float(parameters, "DLSS.Pre.Exposure", "Pre.Exposure");
    contract.exposure_scale = dcs_exposure_float(parameters, "DLSS.Exposure.Scale", "Exposure.Scale");

    std::lock_guard lock(transport_mutex);
    if (!recover_init_contract(ngx)) {
        return reject_transport(
            D3D11TransportStatus::missing_initialization_data
        );
    }
    ID3D11Device* device11{};
    context->GetDevice(&device11);
    auto* const device = find_or_create_device(device11, ngx);
    release(device11);
    if (device == nullptr) {
        return reject_transport(
            D3D11TransportStatus::device_initialization_failed
        );
    }
    ID3D11DeviceContext4* context4{};
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&context4)))) {
        return reject_transport(D3D11TransportStatus::unsupported_context);
    }

    auto* const view = find_or_create_view(*device, contract.view_id);
    auto& slot = view->slots[view->next_slot++ % transport_slot_count];
    auto& textures = view->textures;
    // Shared textures (create_shared_texture): any unordered view orders them all.
    const bool device_unordered = std::any_of(device->views.begin(), device->views.end(),
        [](const TransportView& other) { return other.unordered; });
    if (device_unordered) {
        if (!wait_for_transport_idle(*device, context)) {
            release(context4);
            return reject_transport(D3D11TransportStatus::transport_slot_busy);
        }
        for (auto& other : device->views) other.unordered = false;
    }
    if (!wait_for_slot(*device, context, slot)) {
        release(context4);
        return reject_transport(D3D11TransportStatus::transport_slot_busy);
    }
    resolve_timing(context, slot);
    resolve_dlss_timing(*device, slot);
    const bool textures_match = textures.native_sr == native_sr && slot_matches(
            textures, reconstruction, mv_width, mv_height, nr_depth_capacity_x, nr_depth_capacity_y,
            nr_geometry.width, nr_geometry.height,
            nr_mv_capacity_x, nr_mv_capacity_y, settings.nr_enabled,
            render_width, render_height,
            peripheral_dimensions.width, peripheral_dimensions.height,
            nr_motion_width, nr_motion_height,
            settings.peripheral_dlaa_enabled,
            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before, nr_in_place
        );
    // Resizing frees textures the previous frame (any slot) may still use.
    if (!textures_match && !wait_for_value(*device, context, pending_work(*view))) {
        release(context4);
        return reject_transport(D3D11TransportStatus::transport_slot_busy);
    }
    if (!textures_match) textures.native_sr = native_sr;
    const bool dcs_slot_fresh = !textures_match || !slot.allocator || !slot.timing_end ||
        (settings.nr_enabled && !slot.nr_allocator); // DCS Control (A1 review H2)
    if (dcs_slot_fresh &&
        !initialize_slot(
            *device, slot, textures, reconstruction, mv_width, mv_height, nr_depth_capacity_x, nr_depth_capacity_y,
            nr_geometry.width, nr_geometry.height,
            nr_mv_capacity_x, nr_mv_capacity_y,
            settings.nr_enabled,
            render_width, render_height,
            peripheral_dimensions.width, peripheral_dimensions.height,
            nr_motion_width, nr_motion_height,
            settings.peripheral_dlaa_enabled,
            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before, textures_match, nr_in_place
        )) {
        release(context4);
        return reject_transport(
            D3D11TransportStatus::resource_initialization_failed
        );
    }
    slot.nr_before = nr_before;
    TimingScope timing{context, slot};

    // DCS Control: the game's exposure, for DLSS (auto exposure off) and for DLSS 5 (NrGameExposure).
    ID3D12Resource* dcs_exposure12{};
    const bool dcs_nr_exposure = settings.nr_enabled && settings.nr_game_exposure && !settings.dcs_nr_suppressed;
    if (!native_sr) { // The game's own DLSS reads its inputs directly.
    D3D11_BOX color_box{
        color_x + crop.input_base_x, color_y + crop.input_base_y, 0U,
        color_x + crop.input_base_x + crop.input_width,
        color_y + crop.input_base_y + crop.input_height, 1U
    };
    context->CopySubresourceRegion(textures.color.texture11, 0U, 0U, 0U, 0U,
        color, 0U, &color_box);
    if (!convert_depth_crop(*device, context, depth, depth_desc.Format,
            depth_x + crop.input_base_x, depth_y + crop.input_base_y,
            crop.input_width, crop.input_height, textures.depth)) {
        release(context4);
        return reject_transport(D3D11TransportStatus::depth_conversion_failed);
    }
    D3D11_BOX mv_box{
        mv_x + mv_crop_x, mv_y + mv_crop_y, 0U,
        mv_x + mv_crop_x + mv_width, mv_y + mv_crop_y + mv_height, 1U
    };
    context->CopySubresourceRegion(textures.motion_vectors.texture11, 0U,
        0U, 0U, 0U, motion, 0U, &mv_box);
    }
    if (!native_sr || dcs_nr_exposure) dcs_exposure12 = dcs_copy_transport_exposure(
        *device, *view, context, parameters, contract, !native_sr, dcs_nr_exposure);

    if (settings.peripheral_dlaa_enabled) {
        D3D11_BOX peripheral_color_box{
            color_x, color_y, 0U,
            color_x + render_width,
            color_y + render_height,
            1U
        };
        context->CopySubresourceRegion(
            textures.peripheral_color.texture11, 0U,
            0U, 0U, 0U, color, 0U, &peripheral_color_box
        );
        if (!convert_depth_crop(
                *device, context, depth, depth_desc.Format,
                depth_x, depth_y,
                render_width, render_height,
                textures.peripheral_depth
            )) {
            release(context4);
            return reject_transport(
                D3D11TransportStatus::depth_conversion_failed
            );
        }
        D3D11_BOX peripheral_mv_box{
            mv_x, mv_y, 0U,
            mv_x + nr_motion_width,
            mv_y + nr_motion_height,
            1U
        };
        context->CopySubresourceRegion(
            textures.peripheral_motion_vectors.texture11, 0U,
            0U, 0U, 0U, motion, 0U, &peripheral_mv_box
        );
    }

    if (settings.nr_enabled && !nr_in_place) { // In place: NR reads the SR depth/motion copies above.
        if (!convert_depth_crop(
                *device, context, depth, depth_desc.Format,
                depth_x + nr_depth_x.base,
                depth_y + nr_depth_y.base,
                nr_depth_x.extent,
                nr_depth_y.extent,
                textures.nr_depth
            )) {
            release(context4);
            return reject_transport(
                D3D11TransportStatus::depth_conversion_failed
            );
        }
        D3D11_BOX nr_mv_box{
            mv_x + nr_mv_region_x.base,
            mv_y + nr_mv_region_y.base,
            0U,
            mv_x + nr_mv_region_x.base + nr_mv_region_x.extent,
            mv_y + nr_mv_region_y.base + nr_mv_region_y.extent,
            1U
        };
        context->CopySubresourceRegion(
            textures.nr_motion_vectors.texture11, 0U,
            0U, 0U, 0U, motion, 0U, &nr_mv_box
        );
    }

    if (nr_before && !nr_in_place) {
        const D3D11_BOX nr_box{color_x, color_y, 0U,
            color_x + render_width, color_y + render_height, 1U};
        context->CopySubresourceRegion(textures.nr_color.texture11, 0U, 0U, 0U, 0U, color, 0U, &nr_box);
    }

    const bool measure_dlss = !native_sr && slot.dlss_timing_heap != nullptr &&
        slot.dlss_timing_readback != nullptr &&
        device->timestamp_frequency != 0U &&
        diagnostic_should_sample_gpu_time(
            DiagnosticGpuTiming::foveated_dlss
        );
    ID3D12CommandList* lists[]{device->command_list12};
    struct InputHistoryCompletion {
        DlssViewId view;
        NrProcessingOrder order;
        std::uint32_t width, height;
        bool complete{};
        ~InputHistoryCompletion() {
            if (!complete) static_cast<void>(dlss_nr_input_history_reset(view, order, false, width, height));
        }
    } input_completion{contract.view_id, settings.nr_processing_order, render_width, render_height};
    // DCS Control (A1): this frame's private D3D12 work on the transport worker (dcs_transport_worker.inc).
    const auto dcs_route = cheeky::dcsvr::dcs_worker_route({settings.dcs_transport_worker,
        dcs_worker_latched.load(std::memory_order_acquire), settings.peripheral_dlaa_enabled, settings.nr_enabled,
        settings.dcs_nr_suppressed, nr_before, nr_in_place, settings.eye_independent_coverage});
    const bool dcs_worker_frame = !native_sr && dcs_route == DcsWorkerRoute::worker;
    if (!native_sr && (settings.dcs_transport_worker ||
            dcs_worker_last_route.load(std::memory_order_relaxed) == static_cast<std::uint32_t>(DcsWorkerRoute::worker)))
        dcs_worker_note_route(dcs_route);
    if (native_sr) {
        contract.reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
            false, render_width, render_height) || contract.reset;
        result = native->invoke(native->state);
        if (!ngx_succeeded(result)) {
            // The game's own evaluation ran and failed: report it, never run it twice.
            release(context4);
            diagnostic_note_d3d11_transport_status(D3D11TransportStatus::ngx_evaluation_failed);
            return true;
        }
        static std::atomic<std::uint64_t> native_frames{};
        const auto native_count = ++native_frames;
        if (native_count <= 4U || (native_count & (native_count - 1U)) == 0U)
            trace_event("DX11 transport NR-only: game DX11 DLSS evaluated natively; DLSS-NR only on D3D12 view=%llu frames=%llu",
                static_cast<unsigned long long>(contract.view_id), static_cast<unsigned long long>(native_count));
    } else if (dcs_worker_frame) {
#include "dcs_transport_worker_branch.inc"
    } else {
    const auto ready_value = device->next_fence_value++;
    if (FAILED(context4->Signal(device->fence11, ready_value)) ||
        FAILED(device->queue12->Wait(device->fence12, ready_value)) ||
        FAILED(slot.allocator->Reset()) ||
        FAILED(device->command_list12->Reset(slot.allocator, nullptr))) {
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }

    transition(device->command_list12, textures.color.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.depth.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.motion_vectors.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.output.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    // measure_dlss is decided before the native/private SR split.
    if (measure_dlss) {
        slot.dlss_peripheral_timing_recorded = false;
    }

    bool nr_before_succeeded{};
    if (nr_before && settings.dcs_nr_suppressed) {
        // DCS VR Control: SR only. Same textures and private SR feature as with NR; the NR pass is skipped.
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
    } else if (nr_before) {
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
        // In place, the SR inputs are already readable (NON_PIXEL_SHADER_RESOURCE).
        auto& nr_color_input = nr_in_place ? textures.color : textures.nr_color;
        auto& nr_depth_input = nr_in_place ? textures.depth : textures.nr_depth;
        auto& nr_motion_input = nr_in_place ? textures.motion_vectors : textures.nr_motion_vectors;
        transition(device->command_list12, nr_color_input.resource12,
            nr_in_place ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (!nr_in_place) {
        transition(device->command_list12, textures.nr_depth.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(device->command_list12, textures.nr_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        DlssNrFrame nr_frame{contract.view_id, DlssNrRoute::d3d11_transport,
            device->command_list12, nr_color_input.resource12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nr_depth_input.resource12, nr_motion_input.resource12,
            render_width, render_height, out_width, out_height,
            0U, 0U, render_width, render_height, 0U, 0U, nr_motion_width, nr_motion_height,
            dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_x, render_width),
            dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_y, render_height),
            contract.depth_inverted, contract.reset, contract.create_flags};
        nr_frame.jitter_uv_x = dlss_nr_ngx_motion_uv_scale(contract.jitter_x, render_width);
        nr_frame.jitter_uv_y = dlss_nr_ngx_motion_uv_scale(contract.jitter_y, render_height);
        nr_frame.motion_vectors_jittered = (contract.create_flags & (1U << 2U)) != 0U;
        nr_frame.reset = nr_frame.reset || !dlss_nr_input_history_compatible(contract.view_id,
            settings.nr_processing_order, true, render_width, render_height);
        nr_frame.processing_width = render_width;
        nr_frame.processing_height = render_height;
        nr_frame.dcs_exposure = dcs_exposure12; // DCS Control
        nr_frame.dcs_exposure_multiplier = dcs_nr_exposure_multiplier(contract);
        nr_frame.center = nr_center;
        nr_frame.has_center = has_nr_center;
        nr_frame.reset = nr_frame.reset || nr_gaze_reset;
        auto processing_settings = nr_settings;
        processing_settings.nr_alignment_border_enabled = false;
        nr_attempt.attempted = true;
        nr_before_succeeded = evaluate_dlss_nr(nr_frame, processing_settings);
        if (nr_in_place) {
            // NR wrote its result into the SR colour input; on failure it is untouched.
            transition(device->command_list12, textures.color.resource12,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } else {
        transition(device->command_list12, textures.nr_depth.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        transition(device->command_list12, textures.nr_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        transition(device->command_list12, textures.nr_color.resource12,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (nr_before_succeeded) {
            transition(device->command_list12, textures.color.resource12,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = textures.nr_color.resource12;
            destination.pResource = textures.color.resource12;
            source.Type = destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            const D3D12_BOX box{crop.input_base_x, crop.input_base_y, 0U,
                crop.input_base_x + crop.input_width, crop.input_base_y + crop.input_height, 1U};
            device->command_list12->CopyTextureRegion(&destination, 0U, 0U, 0U, &source, &box);
            transition(device->command_list12, textures.color.resource12,
                D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        transition(device->command_list12, textures.nr_color.resource12,
            D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } // separate NR textures
    }
    if (nr_before && measure_dlss) {
        device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 5U);
        device->command_list12->ResolveQueryData(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP,
            4U, 2U, slot.dlss_timing_readback, 4U * sizeof(std::uint64_t));
    }
    // input_completion is declared before the native/private SR split.
    const bool dcs_input_reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
        nr_before_succeeded, render_width, render_height);
    contract.reset = dcs_input_reset || contract.reset;

    PeripheralDlaaResources peripheral{};
    bool peripheral_ready{};
    if (settings.peripheral_dlaa_enabled) {
        transition(
            device->command_list12, textures.peripheral_color.resource12,
            D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        transition(
            device->command_list12, textures.peripheral_depth.resource12,
            D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        transition(
            device->command_list12, textures.peripheral_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );

        mirror_transport_parameters(
            device->ngx_parameters,
            parameters,
            contract
        );
        dcs_mirror_transport_exposure(*device, contract, dcs_exposure12);
        PeripheralDlaaRequest peripheral_request{};
        peripheral_request.view_id = contract.view_id;
        peripheral_request.command_list = device->command_list12;
        peripheral_request.color = nr_before_succeeded ? textures.nr_color.resource12 : textures.peripheral_color.resource12;
        peripheral_request.depth = textures.peripheral_depth.resource12;
        peripheral_request.motion_vectors =
            textures.peripheral_motion_vectors.resource12;
        peripheral_request.output_template = textures.peripheral_output.resource12;
        peripheral_request.output_override = textures.peripheral_output.resource12;
        peripheral_request.motion_state =
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        peripheral_request.output_state = D3D12_RESOURCE_STATE_COMMON;
        peripheral_request.render_width = render_width;
        peripheral_request.render_height = render_height;
        peripheral_request.source_output_width = out_width;
        peripheral_request.source_output_height = out_height;
        peripheral_request.scale = settings.peripheral_dlaa_scale;
        peripheral_request.preset = settings.peripheral_dlaa_preset;
        peripheral_request.motion_vectors_output_space = !mv_low_res;
        peripheral_request.motion_vector_scale_x =
            contract.motion_vector_scale_x;
        peripheral_request.motion_vector_scale_y =
            contract.motion_vector_scale_y;
        peripheral_request.depth_inverted = contract.depth_inverted;
        // DCS Control: the focus jumped, the periphery did not move: its history stays, as on Cheeky's two other paths.
        peripheral_request.reset = dcs_game_reset || dcs_input_reset;
        peripheral_request.create_flags = contract.create_flags;
        peripheral_request.parameters = device->ngx_parameters;
        peripheral_request.callbacks = ngx.backend;
        D3D12BackendTiming peripheral_timing{};
        peripheral_timing.query_heap =
            measure_dlss ? slot.dlss_timing_heap : nullptr;
        peripheral_timing.begin_query_index = 2U;
        peripheral_timing.end_query_index = 3U;
        peripheral_timing.write_begin_timestamp = true;
        NgxResult peripheral_result{};
        peripheral_ready = evaluate_peripheral_dlaa_ngx(
            peripheral_request,
            peripheral,
            peripheral_result,
            &peripheral_timing
        );
        slot.dlss_peripheral_timing_recorded =
            peripheral_timing.sr_timestamp_written;
        if (measure_dlss && slot.dlss_peripheral_timing_recorded) {
            device->command_list12->ResolveQueryData(
                slot.dlss_timing_heap,
                D3D12_QUERY_TYPE_TIMESTAMP,
                2U, 2U, slot.dlss_timing_readback,
                sizeof(std::uint64_t) * 2U
            );
            slot.dlss_timing_query_count = 4U;
        }
        if (peripheral_ready) {
            restore_peripheral_dlaa_output(
                device->command_list12,
                peripheral
            );
        }

        transition(
            device->command_list12, textures.peripheral_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON
        );
        transition(
            device->command_list12, textures.peripheral_depth.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON
        );
        transition(
            device->command_list12, textures.peripheral_color.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON
        );
    }

    D3D12DlssInputs inputs{};
    inputs.color = textures.color.resource12;
    inputs.depth = textures.depth.resource12;
    inputs.motion_vectors = textures.motion_vectors.resource12;
    inputs.output = textures.output.resource12;
    inputs.exposure = dcs_sr_exposure(contract, dcs_exposure12);
    mirror_transport_parameters(device->ngx_parameters, parameters, contract);
    dcs_mirror_transport_exposure(*device, contract, dcs_exposure12);
    if (measure_dlss) {
        device->command_list12->EndQuery(
            slot.dlss_timing_heap,
            D3D12_QUERY_TYPE_TIMESTAMP,
            0U
        );
    }
    D3D12BackendTiming backend_timing{};
    backend_timing.query_heap = measure_dlss ? slot.dlss_timing_heap : nullptr;
    result = evaluate_d3d12_backend(
        device->command_list12, contract, inputs,
        device->ngx_parameters, reconstruction, ngx.backend,
        &backend_timing, &crop
    );
    if (measure_dlss) {
        if (!backend_timing.sr_timestamp_written) {
            device->command_list12->EndQuery(
                slot.dlss_timing_heap,
                D3D12_QUERY_TYPE_TIMESTAMP,
                1U
            );
        }
        device->command_list12->ResolveQueryData(
            slot.dlss_timing_heap,
            D3D12_QUERY_TYPE_TIMESTAMP,
            0U,
            2U,
            slot.dlss_timing_readback,
            0U
        );
        slot.dlss_timing_query_count =
            nr_before ? 6U : slot.dlss_peripheral_timing_recorded ? 4U : 2U;
    }

    transition(device->command_list12, textures.output.resource12,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.motion_vectors.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.depth.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.color.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (nr_before && !nr_in_place) transition(device->command_list12, textures.nr_color.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(device->command_list12->Close())) {
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    // lists is declared before the native/private SR split.
    device->queue12->ExecuteCommandLists(1U, lists);
    crop_motion12_submitted(device->queue12, 1U, lists);
    collect_crop_motion12();
    slot.done_value = device->next_fence_value++;
    if (FAILED(device->queue12->Signal(device->fence12, slot.done_value)) ||
        FAILED(context4->Wait(device->fence11, slot.done_value))) {
        view->unordered = true;
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    sr_history.evaluated = true;
    if (!ngx_succeeded(result)) {
        slot.dlss_timing_pending = measure_dlss;
        release(context4);
        return reject_transport(D3D11TransportStatus::ngx_evaluation_failed);
    }
    auto composite_contract = contract;
    ID3D11Resource* composite_base = nr_before_succeeded
        ? (nr_in_place ? textures.color.texture11 : textures.nr_color.texture11) : color;
    if (nr_before_succeeded) {
        composite_contract.color_base_x = 0U;
        composite_contract.color_base_y = 0U;
    }
    if (peripheral_ready) {
        composite_base = textures.peripheral_output.texture11;
        composite_contract.color_base_x = 0U;
        composite_contract.color_base_y = 0U;
        composite_contract.render_width = peripheral.working_width;
        composite_contract.render_height = peripheral.working_height;
    }
    auto composite_settings = effective_settings;
    if (nr_before && settings.nr_alignment_border_enabled) {
        DlssNrGeometry border{};
        if (calculate_dlss_nr_geometry(nr_settings, render_width, render_height, border, has_nr_center ? &nr_center : nullptr)) {
            const auto x = scale_range(border.base_x, border.width, out_width, render_width);
            const auto y = scale_range(border.base_y, border.height, out_height, render_height);
            composite_settings.nr_border_x = x.base;
            composite_settings.nr_border_y = y.base;
            composite_settings.nr_border_width = x.extent;
            composite_settings.nr_border_height = y.extent;
        }
    }
    if (!composite_d3d11_crop(
            context,
            composite_base,
            output,
            textures.output.texture11,
            composite_contract,
            crop,
            composite_settings
        )) {
        slot.dlss_timing_pending = measure_dlss;
        release(context4);
        return reject_transport(D3D11TransportStatus::compositing_failed);
    }
    } // private D3D12 SR (skipped when native_sr)

    bool nr_succeeded{};
    if (settings.nr_enabled && !nr_before && !settings.dcs_nr_suppressed) {
        D3D11_BOX output_box{
            output_x + nr_geometry.base_x,
            output_y + nr_geometry.base_y,
            0U,
            output_x + nr_geometry.base_x + nr_geometry.width,
            output_y + nr_geometry.base_y + nr_geometry.height,
            1U
        };
        context->CopySubresourceRegion(
            textures.nr_color.texture11, 0U, 0U, 0U, 0U,
            output, 0U, &output_box
        );

        const auto nr_ready_value = device->next_fence_value++;
        const bool nr_ready =
            SUCCEEDED(context4->Signal(device->fence11, nr_ready_value)) &&
            SUCCEEDED(device->queue12->Wait(device->fence12, nr_ready_value)) &&
            SUCCEEDED(slot.nr_allocator->Reset()) &&
            SUCCEEDED(device->command_list12->Reset(
                slot.nr_allocator, nullptr
            ));
        if (nr_ready) {
            transition(
                device->command_list12, textures.nr_color.resource12,
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS
            );
            transition(
                device->command_list12, textures.nr_depth.resource12,
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
            );
            transition(
                device->command_list12, textures.nr_motion_vectors.resource12,
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
            );
            const auto nr_query_base =
                nr_before ? 6U : slot.dlss_peripheral_timing_recorded ? 4U : 2U;
            if (measure_dlss) {
                device->command_list12->EndQuery(
                    slot.dlss_timing_heap,
                    D3D12_QUERY_TYPE_TIMESTAMP,
                    nr_query_base
                );
            }
            DlssNrFrame nr_frame{
                contract.view_id,
                DlssNrRoute::d3d11_transport,
                device->command_list12,
                textures.nr_color.resource12,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                textures.nr_depth.resource12,
                textures.nr_motion_vectors.resource12,
                nr_depth_x.extent,
                nr_depth_y.extent,
                out_width,
                out_height,
                0U,
                0U,
                nr_depth_x.extent,
                nr_depth_y.extent,
                0U,
                0U,
                nr_mv_region_x.extent,
                nr_mv_region_y.extent,
                dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_x, render_width),
                dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_y, render_height),
                contract.depth_inverted,
                contract.reset,
                contract.create_flags,
                0U,
                0U,
                true,
            };
            nr_frame.jitter_uv_x = dlss_nr_ngx_motion_uv_scale(contract.jitter_x, render_width);
            nr_frame.jitter_uv_y = dlss_nr_ngx_motion_uv_scale(contract.jitter_y, render_height);
            nr_frame.motion_vectors_jittered = (contract.create_flags & (1U << 2U)) != 0U;
            nr_frame.motion_full_width = nr_motion_width;
            nr_frame.motion_full_height = nr_motion_height;
            nr_frame.depth_full_width = render_width;
            nr_frame.depth_full_height = render_height;
            nr_frame.motion_copy_x = nr_mv_region_x.base;
            nr_frame.motion_copy_y = nr_mv_region_y.base;
            nr_frame.depth_copy_x = nr_depth_x.base;
            nr_frame.depth_copy_y = nr_depth_y.base;
            nr_frame.center = nr_center;
            nr_frame.has_center = has_nr_center;
            nr_frame.reset = nr_frame.reset || nr_gaze_reset;
            nr_attempt.attempted = true;
            nr_frame.dcs_exposure = dcs_exposure12; // DCS Control
            nr_frame.dcs_exposure_multiplier = dcs_nr_exposure_multiplier(contract);
            if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nr_succeeded = evaluate_dlss_nr(nr_frame, nr_settings);
            if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
            if (measure_dlss && nr_succeeded) {
                device->command_list12->EndQuery(
                    slot.dlss_timing_heap,
                    D3D12_QUERY_TYPE_TIMESTAMP,
                    nr_query_base + 1U
                );
                device->command_list12->ResolveQueryData(
                    slot.dlss_timing_heap,
                    D3D12_QUERY_TYPE_TIMESTAMP,
                    nr_query_base,
                    2U,
                    slot.dlss_timing_readback,
                    sizeof(std::uint64_t) * nr_query_base
                );
                slot.dlss_timing_query_count = nr_query_base + 2U;
                slot.dlss_nr_timing_foveated = nr_settings.nr_foveated;
            }
            transition(
                device->command_list12, textures.nr_motion_vectors.resource12,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_COMMON
            );
            transition(
                device->command_list12, textures.nr_depth.resource12,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_COMMON
            );
            transition(
                device->command_list12, textures.nr_color.resource12,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COMMON
            );
            if (SUCCEEDED(device->command_list12->Close())) {
                device->queue12->ExecuteCommandLists(1U, lists);
                crop_motion12_submitted(device->queue12, 1U, lists);
                collect_crop_motion12();
                const auto nr_done_value = device->next_fence_value++;
                if (SUCCEEDED(device->queue12->Signal(
                        device->fence12, nr_done_value
                    ))) {
                    slot.done_value = nr_done_value;
                    const bool nr_ordered = SUCCEEDED(context4->Wait(
                            device->fence11, nr_done_value
                        ));
                    if (!nr_ordered) view->unordered = true;
                    if (nr_ordered && nr_succeeded) {
                        context->CopySubresourceRegion(
                            output,
                            0U,
                            output_x + nr_geometry.base_x,
                            output_y + nr_geometry.base_y,
                            0U,
                            textures.nr_color.texture11, 0U, nullptr
                        );
                    } else {
                        nr_succeeded = false;
                    }
                } else {
                    view->unordered = true;
                    nr_succeeded = false;
                    slot.dlss_timing_query_count = 2U;
                }
            } else {
                nr_succeeded = false;
                slot.dlss_timing_query_count = 2U;
            }
        }
    }
    slot.dlss_timing_pending = measure_dlss;
    release(context4);
    timing.finish();
    diagnostic_note_d3d11_transport_status(D3D11TransportStatus::active);
    diagnostic_note_activation(DiagnosticApi::d3d11, crop);
    input_completion.complete = true;
    return true;
}

bool release_d3d11_transport_view(const NgxHandle* const game_handle, const std::uint32_t wait_ms) noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    D3D12NgxInterceptionScope private_dx12_scope;
    if (game_handle == nullptr) return true;
    const auto view_id = static_cast<DlssViewId>(
        reinterpret_cast<std::uintptr_t>(game_handle)
    );
    std::lock_guard lock(transport_mutex);
    for (auto& device : transport_devices) {
        for (auto iterator = device.views.begin();
             iterator != device.views.end(); ++iterator) {
            if (iterator->view_id != view_id) continue;
            // DCS VR Control: on timeout nothing is freed; the view stays whole for a later release.
            if (!drain_transport_work(device, pending_work(*iterator), wait_ms)) return false;
            release_peripheral_dlaa_view(view_id);
            release_d3d12_view(view_id);
            for (auto& slot : iterator->slots) release_slot(slot);
            release_textures(iterator->textures);
            device.views.erase(iterator);
            break;
        }
    }
    return true;
}

// DCS VR Control: drops the depth conversion's cached views of the game's depth
// buffers (each keeps its buffer alive), e.g. the previous mission's.
void dcs_flush_transport_depth_views() noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    std::lock_guard lock(transport_mutex);
    for (auto& device : transport_devices)
        for (auto& cached : device.depth_source_views) { release(cached.srv); cached = {}; }
}

void release_d3d11_d3d12_transport() noexcept {
    // DCS Control (A1, review M3): bounded; never waits when the process is exiting or the worker thread is gone.
    if (!dcs_transport_worker_drain_for_release()) return;
    D3D12NgxInterceptionScope private_dx12_scope;
    std::lock_guard lock(transport_mutex);
    for (auto& device : transport_devices) release_device(device);
    transport_devices.clear();
    init_contract = {};
    transport_feature_paths = {};
}

}  // namespace cheeky::foveated_dlss
